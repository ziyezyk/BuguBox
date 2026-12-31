@echo off
setlocal
rem BuguBox main app build (studio UI + overlay + all play modes + key injection)
rem Optional: set ZIG_EXE=C://path//to//zig.exe to override; otherwise uses %TEMP% zig 0.13.0, then zig on PATH.
rem Optional: set BUGUBOX_DEV=1 to enable debug-only CLI switches (--selftest / --dump-grab / --studio-import= / --render=).
set "DEV_DEFINE="
if defined BUGUBOX_DEV set "DEV_DEFINE=-DBUGUBOX_DEV_TOOLS"
if defined ZIG_EXE set "ZIG=%ZIG_EXE%"
if defined ZIG goto :have_zig
set "ZIG=%TEMP%\zigtool\zig-windows-x86_64-0.13.0\zig.exe"
if exist "%ZIG%" goto :have_zig
where zig >nul 2>nul
if errorlevel 1 (
  echo [x] zig not found: set ZIG_EXE, install zig 0.13.0 on PATH, or place it at %TEMP%\zigtool\zig-windows-x86_64-0.13.0\zig.exe
  exit /b 1
)
set "ZIG=zig"
:have_zig

rem 图标资源：res\app.rc -> res\app.res（zig rc 编译，链接进 exe 供资源管理器显示）
"%ZIG%" rc res\app.rc res\app.res
if errorlevel 1 (
  echo [x] rc failed
  exit /b 1
)

"%ZIG%" c++ -std=c++17 -O2 -municode -DUNICODE -D_UNICODE -DWIN32_LEAN_AND_MEAN %DEV_DEFINE% ^
  -Wall -Wextra -Wshadow -target x86_64-windows-gnu ^
  res\app.res ^
  src\score.cpp src\midi_import.cpp src\json_chart.cpp src\chart_export.cpp src\update_check.cpp src\preview_audio.cpp src\app_main.cpp ^
  src\lane_sound.cpp src\studio_model.cpp src\studio_model_editor.cpp src\chart_rating.cpp src\studio_render.cpp src\studio_pages.cpp src\studio_pages_editor.cpp src\studio_pages_settings.cpp src\studio_pages_modals.cpp src\studio_shell.cpp ^
  src\settings_store.cpp src\target_finder.cpp src\auto_play_notice.cpp src\key_fold.cpp ^
  -Wl,--subsystem,windows ^
  -lgdiplus -lgdi32 -luser32 -lshell32 -lwinmm -lcomdlg32 ^
  -ld3d11 -ldxgi -ld2d1 -ldwrite -ldcomp ^
  -o BuguBox.exe
if errorlevel 1 (
  echo [x] build failed
  exit /b 1
)
echo [ok] BuguBox.exe
