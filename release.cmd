@echo off
setlocal EnableDelayedExpansion
rem -----------------------------------------------------------------------
rem Eyescire Engine - assemble release\ from build\ (run build.cmd first).
rem
rem Ships the editor and exactly the DLLs it loads:
rem   editor.exe            the program
rem   EyescirePlayer.exe    2D desktop export launcher (copied into the game folder)
rem   EyescirePlayer.dll    2D desktop player (loaded by that launcher)
rem   EyescirePlayer3D.exe  started by the editor's Play for 3D scenes
rem   engine.dll            window, drawing, scenes, physics (imported by both exes)
rem   filament_bridge.dll  Filament 3D renderer (loaded beside engine.dll)
rem   msvcp140*.dll, vcruntime140*.dll  what filament_bridge.dll was built with
rem   engine.lib     not loaded at run time: Play/Build link project scripts
rem                  against it (NexaC --dll ... --link engine.lib)
rem   libc++.dll     llvm-mingw C++ runtime  (imported by engine.dll)
rem   libunwind.dll  llvm-mingw unwinder     (imported by libc++.dll / engine.dll)
rem Everything else they import (UCRT api-ms-win-crt-*, gdiplus, winmm,
rem comdlg32, user32, gdi32, kernel32) is part of Windows 10/11.
rem
rem The runtime DLLs are taken from the toolchain that compiled engine.dll,
rem so their versions always match it.
rem
rem NOTE: never "copy ... release\libc++.dll" - COPY treats ++ as concatenate.
rem Always copy into the directory so the source basename is preserved.
rem -----------------------------------------------------------------------

cd /d "%~dp0"

if not exist build\editor.exe (echo build\editor.exe missing - run build.cmd first & exit /b 1)
if not exist build\engine.dll (echo build\engine.dll missing - run build.cmd first & exit /b 1)
if not exist build\EyescirePlayer3D.exe (echo build\EyescirePlayer3D.exe missing - run build.cmd first & exit /b 1)
if not exist build\EyescirePlayer.exe (echo build\EyescirePlayer.exe missing - run build.cmd first & exit /b 1)
if not exist build\EyescirePlayer.dll (echo build\EyescirePlayer.dll missing - run build.cmd first & exit /b 1)

rem A blueprint node that does not build must not get into a release (20 s).
where python >nul 2>&1
if errorlevel 1 (
  echo WARNING: Python not found - the blueprint nodes were not checked
) else (
  echo checking the blueprint nodes...
  python test\check_blueprints.py
  if errorlevel 1 (echo fix the blueprint nodes above first & exit /b 1)
)

rem Prefer the copies build.cmd already staged; fall back to the compiler bin.
set "CXX_DLL=build\libc++.dll"
set "UNW_DLL=build\libunwind.dll"
if not exist "!CXX_DLL!" (
  set "RT_DIR="
  for /f "delims=" %%i in ('clang++ -print-prog-name^=clang++') do set "RT_DIR=%%~dpi"
  set "CXX_DLL=!RT_DIR!libc++.dll"
  set "UNW_DLL=!RT_DIR!libunwind.dll"
)
if not exist "!CXX_DLL!" (echo libc++.dll not found - run build.cmd first & exit /b 1)
if not exist "!UNW_DLL!" (echo libunwind.dll not found - run build.cmd first & exit /b 1)

rem rename first: it fails as a whole if anything inside is open, so a running
rem release\editor.exe can't leave the folder half-deleted
if exist release (
  ren release release_old || (echo release\ is in use - close the editor running from it and retry & exit /b 1)
  rmdir /s /q release_old
)
mkdir release

copy /y build\editor.exe           release\ >nul
copy /y build\EyescirePlayer.exe   release\ >nul
copy /y build\EyescirePlayer.dll   release\ >nul
copy /y build\EyescirePlayer3D.exe release\ >nul
if exist build\EyescirePlayer      copy /y build\EyescirePlayer      release\ >nul
if exist build\libEyescirePlayer.so copy /y build\libEyescirePlayer.so release\ >nul
if exist build\libengine.so        copy /y build\libengine.so        release\ >nul
if exist build\EyescirePlayer3D     copy /y build\EyescirePlayer3D     release\ >nul
if exist build\libfilament_bridge.so copy /y build\libfilament_bridge.so release\ >nul
copy /y build\engine.dll           release\ >nul
copy /y build\engine.lib           release\ >nul
if exist build\filament_bridge.dll (
  copy /y build\filament_bridge.dll release\ >nul
  for %%f in (msvcp140.dll msvcp140_atomic_wait.dll vcruntime140.dll vcruntime140_1.dll) do (
    if not exist build\%%f (echo build\%%f missing - the 3D renderer needs it, run build.cmd & exit /b 1)
    copy /y build\%%f release\ >nul
  )
) else (
  echo WARNING: build\filament_bridge.dll missing - 3D view will fall back to the slow OpenGL/Vulkan path
)
copy /y "!CXX_DLL!"                release\ >nul
if errorlevel 1 (echo FAILED to copy libc++.dll from !CXX_DLL! & exit /b 1)
copy /y "!UNW_DLL!"                release\ >nul
if errorlevel 1 (echo FAILED to copy libunwind.dll from !UNW_DLL! & exit /b 1)
if not exist "release\libc++.dll" (echo release\libc++.dll missing after copy & exit /b 1)
if not exist "release\libunwind.dll" (echo release\libunwind.dll missing after copy & exit /b 1)

if exist build\icons (
  mkdir release\icons
  copy /y build\icons\*.png release\icons\ >nul
)
if exist build\fonts (
  mkdir release\fonts
  copy /y build\fonts\*.* release\fonts\ >nul
)

rem New Project copies its small games from here
xcopy /e /i /q /y build\templates release\templates >nul
if not exist release\templates\third-person\project.eye (echo FAILED to copy templates - run build.cmd first & exit /b 1)

rem web export copies its player from here. This only builds what changed.
echo == web players
python export\web\build.py
if errorlevel 1 (echo FAILED to build the web players, see docs\building.md & exit /b 1)
xcopy /e /i /q /y build\export\web release\export\web >nul
if not exist release\export\web\player3d.wasm.js (echo FAILED to copy build\export\web & exit /b 1)

copy /y LICENSE release\LICENSE.txt >nul
copy /y installer\THIRD_PARTY_LICENSES.txt release\ >nul
if not exist release\THIRD_PARTY_LICENSES.txt (echo FAILED to copy the license texts & exit /b 1)

echo release\:
dir /b release

echo.
echo Optional: run installer.cmd to build release\EyescireSetup.exe
echo ^(GUI installer: engine + eyescire package, optional NexaC / Nexium^)
endlocal
exit /b 0
