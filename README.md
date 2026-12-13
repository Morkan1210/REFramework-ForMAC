# REFramework-ForMAC (`v1.1`)

Apple Silicon **macOS (Wine / CrossOver / Bridgeplay + D3DMetal 4)** 환경에서 **Monster Hunter Wilds** 및 **Ascendance Beta (`3065170`)**, RE Engine DX12 게임을 안정적으로 실행하기 위한 커스텀 포크입니다.

- **릴리스 & 다운로드**: [v1.1 Release (`v1.1-macos`)](https://github.com/Morkan1210/REFramework-ForMAC/releases/tag/v1.1-macos)
- **상세 패치 내역**: [CHANGELOG_MACOS.md](CHANGELOG_MACOS.md)
- **포함 Lua 스크립트**: [scripts/macos/mac_custom_resolutions.lua](scripts/macos/mac_custom_resolutions.lua)

### macOS (Bridgeplay / Wine + D3DMetal 4) 설치 및 권장 설정 (Monster Hunter Wilds)

1. **파일 설치**
   - 릴리스의 `dinput8.dll`을 게임 실행 파일(`MonsterHunterWilds.exe`)과 같은 폴더에 복사합니다.
   - Mac 네이티브 `1.52:1` 해상도(`1920x1260`, `2560x1680`, `3024x1986`, `3840x2522`) 및 외부 모니터 `2560x1440`을 인게임 `해상도 설정` 드롭다운에 추가하려면 `scripts/macos/mac_custom_resolutions.lua`를 게임 폴더 내 `reframework/autorun/` 경로에 복사합니다.
2. **Bridgeplay 권장 환경 설정 (`2246340.conf` / 베타 `3065170.conf`)**
   ```ini
   BACKEND=d3dmetal
   RETINA=1
   DLSS_FG=1
   DLLOVERRIDES=dinput8=n,b
   ```
   *(Apple D3DMetal 4는 2x Frame Generation만 지원하며, 3x/4x Multi-Frame Generation은 지원되지 않습니다.)*
3. **REFramework 권장 설정 (`re2_fw_config.txt`)**
   - Mac 키보드에 `Insert` 키가 없으므로 메뉴 단축키를 **`F2`** 로 지정하는 것을 권장합니다:
     ```ini
     REFrameworkConfig_MenuKey_V2=113
     ```
   - 상하 `16:9` 검은 레터박스를 제거하고 MacBook Pro 노치(펀치홀/메뉴 막대) 영역까지 `1.52:1` 전체화면으로 꽉 채우려면 아래 옵션을 활성화하세요 (`F2 → Graphics → Ultrawide/FOV Options`에서도 설정 가능):
     ```ini
     Graphics_UltrawideFix=true
     Graphics_UltrawideFixVerticalFOV_V2=true
     ```

---

# REFramework [![Build status](https://github.com/praydog/reframework/actions/workflows/dev-release.yml/badge.svg)](https://github.com/praydog/REFramework-nightly/releases)
A mod framework, scripting platform, and modding tool for RE Engine games. Inspired by and uses code from [Kanan](https://github.com/cursey/kanan-new)

## Installation
The last stable build can be downloaded from the [Releases](https://github.com/praydog/REFramework/releases) page.

For newer builds, check out the [Nightly Developer Builds](https://github.com/praydog/REFramework-nightly/releases)

### Non-VR
* Extract only the `dinput8.dll` from the zip file into your game folder.

### VR
* Install SteamVR (unless you're using OpenXR on a supported headset)
* Extract the whole zip file into your corresponding game folder.

[VR Troubleshooting/FAQ](https://github.com/praydog/REFramework/wiki/VR-Troubleshooting)

### Proton/Linux
Add the launch option `WINEDLLOVERRIDES="dinput8.dll=n,b" %command%` to your game through Steam's properties after extraction.

Example game folder: G:\SteamLibrary\steamapps\common\RESIDENT EVIL 2 BIOHAZARD RE2

Supports both DirectX 11 and DirectX 12.

## Included Mods
* Lua Scripting API & Plugin System (All games, check out the [Wiki](https://refdocs.praydog.com))
* VR
  * Generic 6DOF VR support for all games
  * Motion controls for RE2/RE3/RE7/RE8
* First Person (RE2, RE3)
* Manual Flashlight (RE2, RE3, RE8)
* Free Camera (All games)
* Scene Timescale (All games)
* FOV Slider (All games)
* Vignette Disabler (All games)
* Ultrawide/Aspect Ratio fixes (All games)
* GUI Hider/Disabler (All games)

## Included Fixes
* RE8 Startup Crash
* RE8 Stutters (killing enemies, taking damage, etc...)
* MHRise/RE8 crashes related to third party DLLs

## Included Tools (Developer Mode)
* Game Objects Display
* Object Explorer

## Supported Games
* Resident Evil 2
* Resident Evil 3
* Resident Evil 4
* Resident Evil 7
* Resident Evil Village
* Resident Evil Requiem
* Devil May Cry 5
* Street Fighter 6
* Monster Hunter Rise
* Monster Hunter Wilds
* Monster Hunter Stories 3
* Dragon's Dogma 2
* Dead Rising Deluxe Remaster
* Ghosts 'n Goblins Resurrection
* Apollo Justice: Ace Attorney Trilogy
* Kunitsu-Gami: Path of the Goddess
* Onimusha 2: Samurai's Destiny
* Onimusha: Way of the Sword
* Mega Man Star Force Legacy Collection

## Thanks
[SkacikPL](https://github.com/SkacikPL) for originally creating the Manual Flashlight mod.

[cursey](https://github.com/cursey/) for helping develop the VR component and the scripting system.

[The Hitchhiker](https://github.com/youwereeatenbyalid/) and [alphaZomega](https://github.com/alphazolam) for the great help stress testing, creating scripts for the scripting system, and helpful suggestions.
