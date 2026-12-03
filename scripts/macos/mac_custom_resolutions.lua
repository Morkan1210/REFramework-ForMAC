-- mac_custom_resolutions.lua
-- Injects MacBook Pro native 1.52:1 resolutions (including 3024x1986 punch-hole fullscreen)
-- and External 1440p 240Hz resolution directly into Monster Hunter Wilds's
-- app.cGUISystemModuleOption (_BorderlessResolutions / _NormalResolutions via.Size[])
-- and app.user_data.OptionDisplayData (_Resolutions._Items).

local LOG_FILE = "mac_custom_resolutions.log"

local BASE_CUSTOM_RESOLUTIONS = {
    { w = 1920, h = 1260, label = "Mac FHD+ (1.52:1)" },
    { w = 2560, h = 1680, label = "Mac QHD+ (1.52:1)" },
    { w = 2560, h = 1440, label = "External QHD 240Hz (16:9)" },
    { w = 3024, h = 1986, label = "Mac Native Full + Punch-Hole (1.52:1)" },
}

local EXTRA_4K_RESOLUTION = { w = 3840, h = 2522, label = "Mac 4K+ SSAA (1.52:1)" }

local QUICK_APPLY_PRESETS = {
    { w = 1920, h = 1260, label = "1920x1260" },
    { w = 2560, h = 1681, label = "2560x1681" },
    { w = 3024, h = 1986, label = "3024x1986 (Full+PunchHole)" },
    { w = 3840, h = 2522, label = "3840x2522 (4K+)" },
    { w = 2560, h = 1440, label = "2560x1440 (Ext)" },
}

local state = {
    include_4k_ssaa = true,
    hooks_installed = false,
    hook_count = 0,
    startup_injected = false,
    frame_counter = 0,
    tdb_dumped = false,
    in_inject = false,
    last_status = "Waiting for app.GUIManager.<Option>k__BackingField...",
    last_borderless_list = {},
    last_normal_list = {},
    last_userdata_list = {},
    kept_objects = {}, -- Keep references to managed objects/arrays while live
    diag_lines = {},
}

local function add_log(msg)
    local line = "[MacCustomRes] " .. tostring(msg)
    log.info(line)
    table.insert(state.diag_lines, line)
    if #state.diag_lines > 800 then
        table.remove(state.diag_lines, 1)
    end
end

local function flush_log()
    local text = table.concat(state.diag_lines, "\n") .. "\n"
    local ok, err = pcall(fs.write, LOG_FILE, text)
    if not ok then
        log.warn("[MacCustomRes] fs.write failed: " .. tostring(err))
    end
end

local function get_active_targets()
    local list = {}
    for _, item in ipairs(BASE_CUSTOM_RESOLUTIONS) do
        table.insert(list, item)
    end
    if state.include_4k_ssaa then
        table.insert(list, EXTRA_4K_RESOLUTION)
    end
    return list
end

local function safe_call(obj, method_name, ...)
    if obj == nil then return false, nil end
    return pcall(function(...)
        return obj:call(method_name, ...)
    end, ...)
end

local function safe_get_field(obj, field_name)
    if obj == nil then return false, nil end
    return pcall(function()
        return obj:get_field(field_name)
    end)
end

local function safe_set_field(obj, field_name, val)
    if obj == nil then return false, nil end
    return pcall(function()
        obj:set_field(field_name, val)
    end)
end

local function create_managed_instance(td)
    if not td then return nil end
    local ok, inst = pcall(function()
        if td.create_instance_gc_safe then
            return td:create_instance_gc_safe()
        end
        return sdk.create_instance(td:get_full_name())
    end)
    if ok and inst then
        table.insert(state.kept_objects, inst)
        return inst
    end
    return nil
end

local function make_boxed_via_size(w, h)
    local ok_td, size_td = pcall(sdk.find_type_definition, "via.Size")
    if not ok_td or not size_td then
        add_log("TDB Missing: via.Size")
        return nil
    end
    local boxed = create_managed_instance(size_td)
    if not boxed then
        add_log("Failed creating boxed via.Size")
        return nil
    end
    local ok_w = safe_set_field(boxed, "w", w + 0.0)
    local ok_h = safe_set_field(boxed, "h", h + 0.0)
    if not ok_w or not ok_h then
        add_log(string.format("Warning: setting via.Size w/h failed (ok_w=%s, ok_h=%s)", tostring(ok_w), tostring(ok_h)))
    end
    return boxed
end

local function assign_array_element(arr, zero_idx, val)
    local ok, err = pcall(function()
        arr[zero_idx] = val
    end)
    if ok then
        return true
    end
    local ok_set, err_set = safe_call(arr, "Set", zero_idx, val)
    if ok_set then
        return true
    end
    add_log(string.format("Failed array assignment at [%d]: new_index=%s, Set=%s",
        zero_idx, tostring(err), tostring(err_set)))
    return false
end

local function dump_type_and_parent(td_name, include_parent)
    local ok, td = pcall(sdk.find_type_definition, td_name)
    if not ok or not td then
        add_log("TDB Missing: " .. tostring(td_name))
        return
    end
    local cur = td
    local depth = 0
    while cur and depth < 3 do
        local pname = ""
        local ptd = nil
        if cur.get_parent_type then
            local ok_p, p = pcall(function() return cur:get_parent_type() end)
            if ok_p and p then
                ptd = p
                pname = p:get_full_name() or ""
            end
        end
        add_log(string.format("TDB Type[%d]: %s (parent=%s, val=%s, size=%s)",
            depth, tostring(cur:get_full_name()), pname,
            tostring(cur:is_value_type()), tostring(cur:get_size())))

        local ok_f, fields = pcall(function() return cur:get_fields() end)
        if ok_f and fields then
            for _, f in ipairs(fields) do
                local ft = f:get_type()
                add_log(string.format("  Field: %s : %s (static=%s)",
                    tostring(f:get_name()), ft and ft:get_full_name() or "?", tostring(f:is_static())))
            end
        end

        local ok_m, methods = pcall(function() return cur:get_methods() end)
        if ok_m and methods then
            for _, m in ipairs(methods) do
                local rt = m:get_return_type()
                add_log(string.format("  Method: %s(%s) -> %s",
                    tostring(m:get_name()), tostring(m:get_num_params()), rt and rt:get_full_name() or "void"))
            end
        end

        if not include_parent or not ptd or pname == "System.Object" or pname == "" then
            break
        end
        cur = ptd
        depth = depth + 1
    end
end

local function dump_all_diagnostics()
    if state.tdb_dumped then return end
    state.tdb_dumped = true
    add_log("=== Dumping MHW TDB81 Option & Resolution Diagnostics ===")
    dump_type_and_parent("app.cGUISystemModuleOption", false)
    dump_type_and_parent("app.cGUISystemModuleOption.RESOLUTION_SETTING", true)
    dump_type_and_parent("app.user_data.OptionDisplayData", false)
    dump_type_and_parent("app.user_data.OptionDisplayData.cResolutions", false)
    dump_type_and_parent("app.user_data.OptionDisplayData.cResolution", false)
    dump_type_and_parent("via.Size", false)
    flush_log()
end

local function contains_resolution_near(entries, tw, th)
    for _, e in ipairs(entries) do
        if math.abs(e.w - tw) <= 2 and math.abs(e.h - th) <= 2 then
            return true
        end
    end
    return false
end

local function read_size_wh(size_obj)
    if size_obj == nil then return nil, nil end
    local ok_w, w = safe_get_field(size_obj, "w")
    local ok_h, h = safe_get_field(size_obj, "h")
    if ok_w and ok_h and type(w) == "number" and type(h) == "number" then
        return math.floor(w + 0.5), math.floor(h + 0.5)
    end
    return nil, nil
end

local function inject_user_data_resolutions(opt_mod, source_tag)
    if opt_mod == nil then return false end
    local ok_odd, odd = safe_get_field(opt_mod, "_OptionDisplayData")
    if not ok_odd or not odd then return false end

    local ok_cr, cres = safe_get_field(odd, "_Resolutions")
    if not ok_cr or not cres then return false end

    local ok_arr, items_arr = safe_get_field(cres, "_Items")
    if not ok_arr or not items_arr then return false end

    local ok_sz, count = pcall(function() return items_arr:get_size() end)
    if not ok_sz or type(count) ~= "number" or count <= 0 then
        return false
    end

    local ok_etd, elem_td = pcall(sdk.find_type_definition, "app.user_data.OptionDisplayData.cResolution")
    if not ok_etd or not elem_td then return false end

    local entries = {}
    local before_summary = {}
    local template_item = nil

    for i = 0, count - 1 do
        local ok_el, el = pcall(function() return items_arr:get_element(i) end)
        if ok_el and el then
            if not template_item then template_item = el end
            local ok_s, sub = safe_get_field(el, "_Size")
            local w, h = read_size_wh(ok_s and sub or nil)
            if w and h and w > 0 and h > 0 then
                table.insert(entries, { w = w, h = h, obj = el })
                table.insert(before_summary, string.format("%dx%d", w, h))
            else
                table.insert(entries, { w = 0, h = 0, obj = el })
                table.insert(before_summary, "?x?")
            end
        end
    end

    if not template_item then return false end

    local _, tmpl_display_type = safe_get_field(template_item, "_DisplayType")
    local added_count = 0

    for _, target in ipairs(get_active_targets()) do
        if not contains_resolution_near(entries, target.w, target.h) then
            local cloned = create_managed_instance(elem_td)
            if cloned then
                if tmpl_display_type ~= nil then
                    safe_set_field(cloned, "_DisplayType", tmpl_display_type)
                end
                local boxed_size = make_boxed_via_size(target.w, target.h)
                if boxed_size then
                    safe_set_field(cloned, "_Size", boxed_size)
                end
                local _, check_sub = safe_get_field(cloned, "_Size")
                local cw, ch = read_size_wh(check_sub)
                if not cw or not ch then
                    -- Fallback: mutate cloned's inline _Size fields if present
                    if check_sub then
                        safe_set_field(check_sub, "w", target.w + 0.0)
                        safe_set_field(check_sub, "h", target.h + 0.0)
                        safe_set_field(cloned, "_Size", check_sub)
                        cw, ch = read_size_wh(check_sub)
                    end
                end
                add_log(string.format("[%s:_OptionDisplayData] Created cResolution %dx%d (readback=%sx%s)",
                    source_tag, target.w, target.h, tostring(cw), tostring(ch)))
                table.insert(entries, { w = target.w, h = target.h, obj = cloned })
                added_count = added_count + 1
            end
        end
    end

    if added_count > 0 then
        table.sort(entries, function(a, b)
            if a.w ~= b.w then return a.w < b.w end
            return a.h < b.h
        end)
        local ok_na, new_arr = pcall(sdk.create_managed_array, elem_td, #entries)
        if ok_na and new_arr then
            table.insert(state.kept_objects, new_arr)
            for idx, e in ipairs(entries) do
                assign_array_element(new_arr, idx - 1, e.obj)
            end
            safe_set_field(cres, "_Items", new_arr)
        else
            add_log(string.format("[%s:_OptionDisplayData] create_managed_array failed: %s",
                source_tag, tostring(new_arr)))
        end
    end

    local _, verify_arr = safe_get_field(cres, "_Items")
    local after_summary = {}
    if verify_arr then
        local _, vcnt = pcall(function() return verify_arr:get_size() end)
        if type(vcnt) == "number" then
            for i = 0, vcnt - 1 do
                local _, el = pcall(function() return verify_arr:get_element(i) end)
                local _, sub = safe_get_field(el, "_Size")
                local w, h = read_size_wh(sub)
                table.insert(after_summary, (w and h) and string.format("%dx%d", w, h) or "?x?")
            end
        end
    end

    state.last_userdata_list = after_summary
    add_log(string.format("[%s:_OptionDisplayData._Resolutions._Items] BEFORE=[%s] AFTER=[%s] (+%d)",
        source_tag, table.concat(before_summary, ", "), table.concat(after_summary, ", "), added_count))
    return true
end

local function inject_size_array_field(opt_mod, field_name, source_tag)
    if opt_mod == nil then return false end
    local ok_g, arr = safe_get_field(opt_mod, field_name)
    if not ok_g or arr == nil then
        return false
    end

    local ok_sz, count = pcall(function() return arr:get_size() end)
    if not ok_sz or type(count) ~= "number" then
        add_log(string.format("[%s:%s] get_size() failed: %s", source_tag, field_name, tostring(count)))
        return false
    end

    local entries = {}
    local before_summary = {}
    for i = 0, count - 1 do
        local ok_el, el = pcall(function() return arr:get_element(i) end)
        if ok_el and el ~= nil then
            local w, h = read_size_wh(el)
            if w and h and w > 0 and h > 0 then
                table.insert(entries, { w = w, h = h })
                table.insert(before_summary, string.format("%dx%d", w, h))
            else
                table.insert(before_summary, "?x?")
            end
        end
    end

    local added_count = 0
    for _, target in ipairs(get_active_targets()) do
        if not contains_resolution_near(entries, target.w, target.h) then
            table.insert(entries, { w = target.w, h = target.h })
            added_count = added_count + 1
        end
    end

    if added_count > 0 then
        table.sort(entries, function(a, b)
            if a.w ~= b.w then return a.w < b.w end
            return a.h < b.h
        end)

        local ok_td, size_td = pcall(sdk.find_type_definition, "via.Size")
        if not ok_td or not size_td then
            add_log("TDB Missing: via.Size")
            return false
        end

        local ok_na, new_arr = pcall(sdk.create_managed_array, size_td, #entries)
        if not ok_na or not new_arr then
            add_log(string.format("[%s:%s] create_managed_array(via.Size, %d) failed: %s",
                source_tag, field_name, #entries, tostring(new_arr)))
            return false
        end
        table.insert(state.kept_objects, new_arr)

        for idx, e in ipairs(entries) do
            local boxed = make_boxed_via_size(e.w, e.h)
            if boxed then
                assign_array_element(new_arr, idx - 1, boxed)
            end
        end

        local ok_set, err_set = safe_set_field(opt_mod, field_name, new_arr)
        if not ok_set then
            add_log(string.format("[%s:%s] set_field failed: %s", source_tag, field_name, tostring(err_set)))
        end
    end

    -- Re-read back to verify actual array stored on opt_mod
    local _, verify_arr = safe_get_field(opt_mod, field_name)
    local after_summary = {}
    if verify_arr then
        local _, vcnt = pcall(function() return verify_arr:get_size() end)
        if type(vcnt) == "number" then
            for i = 0, vcnt - 1 do
                local _, el = pcall(function() return verify_arr:get_element(i) end)
                local w, h = read_size_wh(el)
                table.insert(after_summary, (w and h) and string.format("%dx%d", w, h) or "?x?")
            end
        end
    end

    add_log(string.format("[%s:%s] BEFORE=[%s] AFTER=[%s] (+%d)",
        source_tag, field_name,
        table.concat(before_summary, ", "),
        table.concat(after_summary, ", "),
        added_count))

    if field_name == "_BorderlessResolutions" then
        state.last_borderless_list = after_summary
    elseif field_name == "_NormalResolutions" then
        state.last_normal_list = after_summary
    end

    return true
end

local function inject_into_option_module(opt_mod, source_tag)
    if opt_mod == nil or state.in_inject then return false end
    state.in_inject = true
    local did_any = false

    local ok, err = pcall(function()
        dump_all_diagnostics()
        local ok_b = inject_size_array_field(opt_mod, "_BorderlessResolutions", source_tag)
        local ok_n = inject_size_array_field(opt_mod, "_NormalResolutions", source_tag)
        did_any = ok_b or ok_n

        if ok_b then
            state.last_status = string.format("Active (%s): %s",
                source_tag, table.concat(state.last_borderless_list, ", "))
        elseif did_any then
            state.last_status = string.format("Partial (%s) — see log", source_tag)
        end
    end)

    state.in_inject = false
    if not ok then
        add_log(string.format("[%s] ERROR: %s", source_tag, tostring(err)))
        state.last_status = "Error: " .. tostring(err)
    end
    flush_log()
    return did_any
end

local function get_live_option_module()
    local ok_gm, gm = pcall(sdk.get_managed_singleton, "app.GUIManager")
    if not ok_gm or not gm then return nil end

    for _, fname in ipairs({ "<Option>k__BackingField", "_Option", "Option" }) do
        local ok_f, opt = safe_get_field(gm, fname)
        if ok_f and opt then return opt end
    end
    local ok_c, opt_c = safe_call(gm, "get_Option")
    if ok_c and opt_c then return opt_c end
    return nil
end

local function setup_hooks()
    if state.hooks_installed then return end
    state.hooks_installed = true

    local ok_td, opt_td = pcall(sdk.find_type_definition, "app.cGUISystemModuleOption")
    if not ok_td or not opt_td then
        add_log("TDB Missing at startup: app.cGUISystemModuleOption")
        flush_log()
        return
    end

    local target_names = {
        updateResolutions = true,
        setupDisplaySettings = true,
        displaySettingChanged = true,
        windowModeChangeEventWithStatus = true,
        getResolutions = true,
        get_Resolutions = true,
    }

    local ok_m, methods = pcall(function() return opt_td:get_methods() end)
    if ok_m and methods then
        for _, m in ipairs(methods) do
            local mname = m:get_name() or ""
            if target_names[mname] then
                local self_stack = {}
                local ok_h, err_h = pcall(sdk.hook, m,
                    function(args)
                        local obj = nil
                        if args and args[2] then
                            local ok_mobj, managed = pcall(sdk.to_managed_object, args[2])
                            if ok_mobj then obj = managed end
                        end
                        table.insert(self_stack, obj or false)
                    end,
                    function(retval)
                        local obj = table.remove(self_stack)
                        if obj and obj ~= false and not state.in_inject then
                            inject_into_option_module(obj, "post:" .. mname)
                        end
                        return retval
                    end
                )
                if ok_h then
                    state.hook_count = state.hook_count + 1
                    add_log("Hooked app.cGUISystemModuleOption." .. mname)
                else
                    add_log("Failed hooking " .. mname .. ": " .. tostring(err_h))
                end
            end
        end
    end

    flush_log()
end

local function apply_renderer_window_resolution(w, h)
    local ok_ren, ren = pcall(sdk.get_native_singleton, "via.render.Renderer")
    if not ok_ren or not ren then
        state.last_status = "via.render.Renderer singleton not available"
        add_log(state.last_status)
        flush_log()
        return
    end

    local ok_v2td, vec2_td = pcall(sdk.find_type_definition, "via.vec2")
    if not ok_v2td or not vec2_td then
        state.last_status = "TDB Missing: via.vec2"
        add_log(state.last_status)
        flush_log()
        return
    end

    local v2 = create_managed_instance(vec2_td)
    if not v2 then
        state.last_status = "Failed creating via.vec2"
        add_log(state.last_status)
        flush_log()
        return
    end
    safe_set_field(v2, "x", w + 0.0)
    safe_set_field(v2, "y", h + 0.0)

    local ok_call, err_call = safe_call(ren, "set_NormalWindowResolution", v2)
    add_log(string.format("Renderer:set_NormalWindowResolution(%dx%d) -> ok=%s (%s)",
        w, h, tostring(ok_call), tostring(err_call)))
    state.last_status = string.format("Applied %dx%d via Renderer (ok=%s)", w, h, tostring(ok_call))
    flush_log()
end

setup_hooks()

re.on_frame(function()
    if state.startup_injected then return end
    state.frame_counter = state.frame_counter + 1
    if state.frame_counter % 60 ~= 0 then return end

    local opt_mod = get_live_option_module()
    if opt_mod then
        local ok_b, b_arr = safe_get_field(opt_mod, "_BorderlessResolutions")
        if ok_b and b_arr ~= nil then
            if inject_into_option_module(opt_mod, "StartupLive") then
                state.startup_injected = true
                return
            end
        end
    end

    if state.frame_counter >= 3600 then
        dump_all_diagnostics()
        state.startup_injected = true
        add_log("Startup polling stopped; relying on hooks.")
        flush_log()
    end
end)

re.on_draw_ui(function()
    if imgui.tree_node("Mac Custom Resolutions & Punch-Hole Fullscreen") then
        imgui.text(string.format("Hooks: %d | Startup injected: %s",
            state.hook_count, tostring(state.startup_injected)))
        imgui.text("Status: " .. tostring(state.last_status))

        local changed, new_val = imgui.checkbox("Include 3840 x 2522 (Mac 4K+ SSAA)", state.include_4k_ssaa)
        if changed then
            state.include_4k_ssaa = new_val
            local opt_mod = get_live_option_module()
            if opt_mod then
                inject_into_option_module(opt_mod, "Toggle4K")
            end
        end

        if imgui.button("Re-inject Dropdown List") then
            local opt_mod = get_live_option_module()
            if opt_mod then
                inject_into_option_module(opt_mod, "ManualReinject")
            else
                state.last_status = "GUIManager.<Option> not ready yet."
            end
        end

        imgui.same_line()
        if imgui.button("Dump TDB Diagnostics") then
            state.tdb_dumped = false
            dump_all_diagnostics()
        end

        if #state.last_borderless_list > 0 then
            imgui.text("Borderless (_BorderlessResolutions): " .. table.concat(state.last_borderless_list, ", "))
        end
        if #state.last_normal_list > 0 then
            imgui.text("Windowed (_NormalResolutions): " .. table.concat(state.last_normal_list, ", "))
        end
        if #state.last_userdata_list > 0 then
            imgui.text("OptionDisplayData._Resolutions: " .. table.concat(state.last_userdata_list, ", "))
        end

        imgui.text("Quick Direct Apply (via.render.Renderer):")
        for idx, p in ipairs(QUICK_APPLY_PRESETS) do
            if idx > 1 and idx ~= 4 then
                imgui.same_line()
            end
            if imgui.button(p.label) then
                apply_renderer_window_resolution(p.w, p.h)
            end
        end

        imgui.text("Log: reframework/data/" .. LOG_FILE)
        imgui.tree_pop()
    end
end)
