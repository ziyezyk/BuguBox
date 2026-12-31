@echo off
setlocal
if not exist build-test mkdir build-test
rem Optional: set ZIG_EXE=C://path//to//zig.exe to override; otherwise uses %TEMP% zig 0.13.0, then zig on PATH.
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

call :run_test test_score "src\score.cpp tools\test_score.cpp" "" "score test"
if errorlevel 1 exit /b 1
call :run_test test_key_fold "src\score.cpp src\key_fold.cpp tools\test_key_fold.cpp" "" "key fold test"
if errorlevel 1 exit /b 1
call :run_test test_midi "src\score.cpp src\midi_import.cpp tools\test_midi.cpp" "" "midi test"
if errorlevel 1 exit /b 1
call :run_test test_json_chart "src\score.cpp src\json_chart.cpp tools\test_json_chart.cpp" "" "json chart test"
if errorlevel 1 exit /b 1
call :run_test test_chart_export "src\score.cpp src\midi_import.cpp src\json_chart.cpp src\chart_export.cpp tools\test_chart_export.cpp" "" "chart export test"
if errorlevel 1 exit /b 1
call :run_test test_preview_audio "src\score.cpp src\preview_audio.cpp tools\test_preview_audio.cpp" "-lwinmm" "preview audio test"
if errorlevel 1 exit /b 1
call :run_test test_editor_model "src\score.cpp src\key_fold.cpp src\midi_import.cpp src\json_chart.cpp src\studio_model.cpp src\studio_model_editor.cpp src\chart_rating.cpp src\auto_play_notice.cpp tools\test_editor_model.cpp" "" "editor model test"
if errorlevel 1 exit /b 1
call :run_test test_rating "src\score.cpp src\chart_rating.cpp tools\test_rating.cpp" "" "rating test"
if errorlevel 1 exit /b 1
call :run_test test_target "src\score.cpp src\key_fold.cpp src\midi_import.cpp src\json_chart.cpp src\studio_model.cpp src\studio_model_editor.cpp src\chart_rating.cpp src\settings_store.cpp src\auto_play_notice.cpp src\target_finder.cpp tools\test_target.cpp" "-luser32 -lgdi32" "target settings test"
if errorlevel 1 exit /b 1
call :run_test test_auto_play "src\score.cpp src\key_fold.cpp src\midi_import.cpp src\json_chart.cpp src\studio_model.cpp src\studio_model_editor.cpp src\chart_rating.cpp src\settings_store.cpp src\auto_play_notice.cpp tools\test_auto_play.cpp" "" "auto play test"
if errorlevel 1 exit /b 1
call :run_test test_lane_sound "src\lane_sound.cpp tools\test_lane_sound.cpp" "-lwinmm" "lane sound test"
if errorlevel 1 exit /b 1
call :run_test test_update_check "src\update_check.cpp tools\test_update_check.cpp" "" "update check test"
if errorlevel 1 exit /b 1
exit /b 0

:run_test
rem %1=输出名 %2=源文件列表 %3=链接库 %4=失败提示
"%ZIG%" c++ -std=c++17 -O2 -DUNICODE -D_UNICODE -DWIN32_LEAN_AND_MEAN ^
  -Wall -Wextra -Wshadow -Werror=shadow -target x86_64-windows-gnu -Isrc ^
  %~2 %~3 -o build-test\%~1.exe
if errorlevel 1 ( echo [x] %~4 build failed & exit /b 1 )
build-test\%~1.exe
if errorlevel 1 exit /b 1
exit /b 0
