@echo off
setlocal
rem xbgd-studio main app build (minimal runnable: layered window + .xbgd falling notes)
set "ZIG=%TEMP%\zigtool\zig-windows-x86_64-0.13.0\zig.exe"
if exist "%ZIG%" goto :have_zig
where zig >nul 2>nul
if errorlevel 1 (
  echo [x] zig not found: install zig 0.13.0 on PATH or at %TEMP%\zigtool\zig-windows-x86_64-0.13.0\zig.exe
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

"%ZIG%" c++ -std=c++17 -O2 -municode -DUNICODE -D_UNICODE -DWIN32_LEAN_AND_MEAN ^
  -Wall -Wextra -Wshadow -target x86_64-windows-gnu ^
  res\app.res ^
  src\score.cpp src\midi_import.cpp src\preview_audio.cpp src\app_main.cpp ^
  src\lane_sound.cpp src\studio_model.cpp src\chart_rating.cpp src\studio_render.cpp src\studio_pages.cpp src\studio_shell.cpp ^
  src\settings_store.cpp src\target_finder.cpp src\auto_play_notice.cpp src\key_fold.cpp ^
  -Wl,--subsystem,windows ^
  -lgdiplus -lgdi32 -luser32 -lshell32 -lwinmm -lcomdlg32 ^
  -o xbgd-studio.exe
if errorlevel 1 (
  echo [x] build failed
  exit /b 1
)
echo [ok] xbgd-studio.exe
