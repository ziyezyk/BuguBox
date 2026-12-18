@echo off
setlocal
if not exist build-test mkdir build-test
set "ZIG=%TEMP%\zigtool\zig-windows-x86_64-0.13.0\zig.exe"
if exist "%ZIG%" goto :have_zig
where zig >nul 2>nul
if errorlevel 1 (
  echo [x] zig not found: install zig 0.13.0 on PATH or at %TEMP%\zigtool\zig-windows-x86_64-0.13.0\zig.exe
  exit /b 1
)
set "ZIG=zig"
:have_zig
"%ZIG%" c++ -std=c++17 -O2 -DUNICODE -D_UNICODE -DWIN32_LEAN_AND_MEAN ^
  -Wall -Wextra -Wshadow -target x86_64-windows-gnu -Isrc ^
  src\score.cpp tools\test_score.cpp ^
  -o build-test\test_score.exe
if errorlevel 1 ( echo [x] build failed & exit /b 1 )
build-test\test_score.exe
if errorlevel 1 exit /b 1
"%ZIG%" c++ -std=c++17 -O2 -DUNICODE -D_UNICODE -DWIN32_LEAN_AND_MEAN ^
  -Wall -Wextra -Wshadow -target x86_64-windows-gnu -Isrc ^
  src\score.cpp src\key_fold.cpp tools\test_key_fold.cpp ^
  -o build-test\test_key_fold.exe
if errorlevel 1 ( echo [x] key fold test build failed & exit /b 1 )
build-test\test_key_fold.exe
if errorlevel 1 exit /b 1
"%ZIG%" c++ -std=c++17 -O2 -DUNICODE -D_UNICODE -DWIN32_LEAN_AND_MEAN ^
  -Wall -Wextra -Wshadow -target x86_64-windows-gnu -Isrc ^
  src\score.cpp src\midi_import.cpp tools\test_midi.cpp ^
  -o build-test\test_midi.exe
if errorlevel 1 ( echo [x] midi test build failed & exit /b 1 )
build-test\test_midi.exe
if errorlevel 1 exit /b 1
"%ZIG%" c++ -std=c++17 -O2 -DUNICODE -D_UNICODE -DWIN32_LEAN_AND_MEAN ^
  -Wall -Wextra -Wshadow -target x86_64-windows-gnu -Isrc ^
  src\score.cpp src\preview_audio.cpp tools\test_preview_audio.cpp ^
  -lwinmm -o build-test\test_preview_audio.exe
if errorlevel 1 ( echo [x] preview audio test build failed & exit /b 1 )
build-test\test_preview_audio.exe
if errorlevel 1 exit /b 1
"%ZIG%" c++ -std=c++17 -O2 -DUNICODE -D_UNICODE -DWIN32_LEAN_AND_MEAN ^
  -Wall -Wextra -Wshadow -target x86_64-windows-gnu -Isrc ^
  src\score.cpp src\key_fold.cpp src\midi_import.cpp src\studio_model.cpp src\chart_rating.cpp src\auto_play_notice.cpp tools\test_editor_model.cpp ^
  -o build-test\test_editor_model.exe
if errorlevel 1 ( echo [x] editor model test build failed & exit /b 1 )
build-test\test_editor_model.exe
if errorlevel 1 exit /b 1
"%ZIG%" c++ -std=c++17 -O2 -DUNICODE -D_UNICODE -DWIN32_LEAN_AND_MEAN ^
  -Wall -Wextra -Wshadow -target x86_64-windows-gnu -Isrc ^
  src\score.cpp src\chart_rating.cpp tools\test_rating.cpp ^
  -o build-test\test_rating.exe
if errorlevel 1 ( echo [x] rating test build failed & exit /b 1 )
build-test\test_rating.exe
if errorlevel 1 exit /b 1
"%ZIG%" c++ -std=c++17 -O2 -DUNICODE -D_UNICODE -DWIN32_LEAN_AND_MEAN ^
  -Wall -Wextra -Wshadow -target x86_64-windows-gnu -Isrc ^
  src\score.cpp src\key_fold.cpp src\midi_import.cpp src\studio_model.cpp src\chart_rating.cpp src\settings_store.cpp src\auto_play_notice.cpp tools\test_target.cpp ^
  -o build-test\test_target.exe
if errorlevel 1 ( echo [x] target settings test build failed & exit /b 1 )
build-test\test_target.exe
if errorlevel 1 exit /b 1
"%ZIG%" c++ -std=c++17 -O2 -DUNICODE -D_UNICODE -DWIN32_LEAN_AND_MEAN ^
  -Wall -Wextra -Wshadow -target x86_64-windows-gnu -Isrc ^
  src\score.cpp src\key_fold.cpp src\midi_import.cpp src\studio_model.cpp src\chart_rating.cpp src\settings_store.cpp src\auto_play_notice.cpp tools\test_auto_play.cpp ^
  -o build-test\test_auto_play.exe
if errorlevel 1 ( echo [x] auto play test build failed & exit /b 1 )
build-test\test_auto_play.exe
if errorlevel 1 exit /b 1
"%ZIG%" c++ -std=c++17 -O2 -DUNICODE -D_UNICODE -DWIN32_LEAN_AND_MEAN ^
  -Wall -Wextra -Wshadow -target x86_64-windows-gnu -Isrc ^
  src\lane_sound.cpp tools\test_lane_sound.cpp ^
  -lwinmm -o build-test\test_lane_sound.exe
if errorlevel 1 ( echo [x] lane sound test build failed & exit /b 1 )
build-test\test_lane_sound.exe
if errorlevel 1 exit /b 1
