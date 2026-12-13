# REFramework-ForMAC Changelog

## v1.1 (2026-12-13)

**Monster Hunter Wilds: Ascendance Beta test (`AppID 3065170`)** 호환성 지원 및 Wine/macOS 환경의 `WindowsMessageHook` 네이티브 스레드 크래시를 해결한 업데이트입니다.

### 검증 환경
- **하드웨어 / OS**: Apple Silicon (macOS, Built-in `3024 × 1986` 120Hz)
- **호환 레이어**: Bridgeplay (`bridgeplay-proton-winecx-11.17`, `D3DMetal`)
- **대상 게임**: Monster Hunter Wilds: Ascendance Beta test (`AppID 3065170`, `buildid: 27268933`, REType `0x60` 레이아웃)
- **권장 실행 옵션 (`3065170.conf` / `2246340.conf`)**: `BACKEND=d3dmetal`, `RETINA=1`, `MSYNC=1`, `NVAPI=1`, `D3DM_ENABLE_METALFX=1`, `DLSS_FG=1`, `DLLOVERRIDES=dinput8=n,b`
- **배포 바이너리 SHA-256 (`dinput8.dll`)**:
  `025a9ccebbca889b1c4095806deed3e2a6b4baee97da34812a2c77b0c736505b` (커밋 `cd4854a`, GitHub Actions Run `49101442601`)

### 주요 수정 사항 및 패치 내역
- **`8d2adb9` (Upstream `praydog/REFramework` `8dc5fef` 병합)**:
  - `8dc5fef`: `REType` `0x60`/`0x68` 레이아웃을 게임 ID 테이블 대신 런타임에서 자동 감지하도록 반영 (Ascendance Beta 싱글톤/REType 스캔 크래시 해결).
  - `a94e6d7`: MH Wilds 베타에서 `UpdateTransform`이 엉뚱한 함수를 후킹하던 문제 수정 반영.
  - `898a284`, `9fa0902`, `2463061`: D3D12 멀티 윈도우 SwapChain/Present 데드락 방지 반영.
  - `dc8a6f9` (`#1912`): Lua/플러그인 콜백을 엔진 Managed Frame 내부에서 실행하도록 안정화.
- **`cd4854a` (`src/WindowsMessageHook.cpp`)**:
  - Wine/macOS(`D3D12Hook::is_wine_on_macos()`) 환경에서 `WindowsMessageHook` 생성자·소멸자의 `utility::ThreadSuspender`를 생략하도록 수정.
  - `SetWindowLongPtr` 전후로 프로세스 내 모든 스레드를 일괄 `SuspendThread`/`ResumeThread` 할 때 macOS 네이티브 스레드(`dyld shared cache`)에서 간헐적으로 발생하던 `0xc0000005` Access Violation 크래시를 근본 해결.

---

## v1.0 (2026-12-03)

Apple Silicon macOS (Wine / Bridgeplay + D3DMetal 4) 환경에서 **Monster Hunter Wilds** 및 RE Engine DX12 타이틀을 안정적으로 구동하기 위한 첫 정식 릴리스입니다.

### 검증 환경
- **하드웨어 / OS**: Apple Silicon (M5 Max, macOS 27.2.1, Built-in `3024 × 1986` 120Hz PROLED XDR)
- **호환 레이어**: Bridgeplay (`bridgeplay-proton-winecx-11.17`, `D3DMetal 4.0b3`)
- **대상 게임**: Monster Hunter Wilds (`patch_015` / TDB v81)
- **권장 실행 옵션**: `BACKEND=d3dmetal`, `RETINA=1`, `DLSS_FG=1` (2x), `DLLOVERRIDES=dinput8=n,b`, REFramework 메뉴 키 `F2` (`REFrameworkConfig_MenuKey_V2=113`)
- **배포 바이너리 SHA-256 (`dinput8.dll`)**:
  `5f204f9b8fd96b5237c107ceab5ad56718e5dfef96f5286bccefa07b5f2483d5`

---

### 주요 수정 사항 및 패치 내역

#### 1. D3D12 / D3DMetal 4 후킹 및 macOS Wine 안정화 (`src/D3D12Hook.cpp`, `src/D3D12Hook.hpp`)
- **`96f5ac9`**: Upstream macOS `D3D12Hook` 패치(`praydog/REFramework#1847`) 기반 반영.
- **`038bfe5`, `02e0d15`**: D3DMetal 네이티브 macOS 힙(`0x7f...`) 포인터 탐색 시 Win32 VEH 크래시가 발생하지 않도록 `ReadProcessMemory(GetCurrentProcess(), ...)` 기반 `safe_read_memory` / `safe_read_ptr` 및 RAII `dummy_cleanup` `ScopeGuard` 적용.
- **`66b47a7`**:
  - 안전하지 않은 COM 메서드 호출 없이 `swap_chain1 + 0x18` 위치의 `D3DMCommandQueue*`(`delta = -0x58` / `-88`)를 자동 탐지하는 `scan_for_d3dmetal_subobject_match` 구현.
  - `g_framework == nullptr` 상태에서 `D3D12Hook::unhook()` 호출 시 발생하던 무한 스핀 데드락 수정.
- **`2374ce0`** (해상도/DLSS 전환 시 프리징 해결):
  - Wine `VirtualQuery`가 macOS `dyld`로 매핑된 `D3DMetal.framework` 코드 영역(`0x216...`)을 `MEM_FREE`로 보고하더라도 `is_likely_code_ptr()`가 `safe_read_memory` 폴백으로 검증하도록 수정.
  - Wine/macOS 백그라운드 스레드에서 `::DestroyWindow`를 반복 호출할 때 발생하던 `win32u` ↔ `winemac` AB-BA 교착 상태(`응답 없음`)를 정적 숨김 더미 `HWND`(`s_wine_dummy_hwnd`) 재사용으로 근본 해결.

#### 2. macOS Wine 마우스 커서 숨김 수정 (`src/REFramework.cpp`, `src/REFramework.hpp`)
- **`11e97e5`**: `RE_TOGGLE_CURSOR` 전환 시 UI 스레드에서 `ShowCursor` 참조 카운트가 누적 누수되지 않도록 `m_ref_forced_cursor_visible`로 추적·클램핑하고 `SetCursor(nullptr)`를 일관되게 호출해 인게임에서 커서가 숨겨지지 않던 문제 수정.

#### 3. Mac 네이티브 비율 및 외부 240Hz 모니터 해상도 지원 (`src/D3D12Hook.cpp`, `scripts/macos/mac_custom_resolutions.lua`)
- **`11e97e5`, `9f670ae`**: Wine/macOS 초기 DXGI (`IDXGIOutput::GetDisplayModeList`, `IDXGIOutput1::GetDisplayModeList1`) 및 Win32 (`EnumDisplaySettingsW`, `EnumDisplaySettingsExW`) 디스플레이 모드 주입 훅 추가 (`9f670ae`에서 `FunctionHook::get_original` 템플릿 시그니처 수정).
- **`scripts/macos/mac_custom_resolutions.lua`**:
  - Monster Hunter Wilds의 `app.GUIManager.<Option>k__BackingField` (`app.cGUISystemModuleOption`)의 `updateResolutions`, `setupDisplaySettings`, `displaySettingChanged`, `windowModeChangeEventWithStatus`를 후킹해 `_BorderlessResolutions` 및 `_NormalResolutions`(`via.Size[]`)에 아래 해상도를 직접 주입·정렬:
    - `1920 × 1260` (MacBook Pro `1.52:1` FHD급)
    - `2560 × 1680` / `2560 × 1681` (MacBook Pro `1.52:1` QHD급, ±2px 중복 제거)
    - `3024 × 1986` (MacBook Pro 네이티브 최대 / **상단 펀치홀·메뉴 막대 포함 전체화면**)
    - `3840 × 2522` (MacBook Pro `1.52:1` 4K급 SSAA — `F2` UI 체크박스로 켜기/끄기 가능)
    - `2560 × 1440` (외부 240Hz QHD 모니터용 `16:9`)
  - `F2 → ScriptRunner / Script Generated UI`에서 드롭다운 재주입, 4K급 해상도 토글, `via.render.Renderer:set_NormalWindowResolution` 직접 적용 버튼 제공.

#### 4. 상단 펀치홀(노치 / 메뉴 막대) 포함 `1.52:1` 전체화면 가이드
- Monster Hunter Wilds는 `16:9` ~ `21:9` 외 비율에서 `via.SceneView.DisplayType`을 `Uniform16x9`로 고정해 상하 검은 레터박스를 생성합니다.
- `3024 × 1986` 테두리 없는 창 해상도 + REFramework **`Graphics_UltrawideFix=true`**(`F2 → Graphics → Ultrawide/FOV Options → Ultrawide/FOV/Aspect Ratio Fix`)를 함께 사용하면 `DisplayType::Fit`과 세로 FOV 보정이 적용되어 상하 검은 여백 없이 노치·메뉴 막대 영역까지 꽉 채워 출력됩니다.

#### 5. macOS 빌드 CI 워크플로우 최적화 (`CMakeLists.txt`, `.github/workflows/build-macos.yml`)
- **`7f22405`, `84b69ef`, `48393f0`**: Ninja + `sccache` 기반 GitHub Actions 빌드 파이프라인(`-DDIRECTX_ARCH=x64`, `cmd` 셸, `cimgui` `COMPILE_DEFINITIONS` 멀티라인 탭/개행 정리) 구축으로 증분 빌드 시간을 약 4~9분 수준으로 단축.

---

### 알려진 플랫폼 참고 사항
- Apple `D3DMetal.framework`는 단일 프레임 보간(`DLSS_FG=1`, 최대 **2x**)만 구현되어 있으며, DLSS 4 Multi-Frame Generation(3x/4x)은 D3DMetal 드라이버 차원에서 지원되지 않습니다.
