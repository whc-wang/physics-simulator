@echo off
setlocal enabledelayedexpansion
rem ============================================================================
rem  physics-simulator Windows build script (MSVC + Qt5 + CUDA optional)
rem
rem  Usage:
rem    build.bat                 configure + build Release, then deploy Qt runtime
rem                              (windeployqt) next to the exes so they run standalone
rem    build.bat --no-deploy     build only, skip windeployqt (use PATH to Qt bin instead)
rem    build.bat --clean         delete build directory before configuring
rem
rem  Environment overrides:
rem    QTDIR=C:\Qt\5.15.2\msvc2019_64   Qt5 MSVC installation (auto-detected if unset)
rem    CUDA_PATH=...                    CUDA Toolkit (auto-detected if unset)
rem    ARCH=86                          CUDA GPU arch (auto-detected via nvidia-smi)
rem    BUILD_TYPE=Release               CMake build type
rem    NO_GPU=1 / NO_CPU=1              skip GPU / CPU engine targets
rem    NO_DEPLOY=1                      same as --no-deploy
rem    EXTRA_CMAKE_ARGS=...             extra arguments passed to cmake configure
rem ============================================================================
cd /d "%~dp0"
set "ROOT=%CD%"
set "BUILD_DIR=%ROOT%\build"
if not defined BUILD_TYPE set "BUILD_TYPE=Release"
rem Deploy Qt DLLs by default so double-clicking the exes works without Qt in PATH
if not defined DEPLOY if not defined NO_DEPLOY set "DEPLOY=1"
if defined NO_DEPLOY set "DEPLOY=0"

:parse_args
if "%~1"=="" goto args_done
if /I "%~1"=="--deploy" set "DEPLOY=1"
if /I "%~1"=="--no-deploy" set "DEPLOY=0"
if /I "%~1"=="--clean" set "CLEAN=1"
if /I "%~1"=="--help" goto usage
if /I "%~1"=="-h" goto usage
shift
goto parse_args
:args_done

rem ---------------- 1. MSVC environment ----------------
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" (
  echo error: vswhere.exe not found. Please install Visual Studio with the C++ toolset.
  exit /b 1
)
set "VSPATH="
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSPATH=%%i"
if not defined VSPATH (
  echo error: no Visual Studio installation with MSVC x64 toolset was found.
  exit /b 1
)
call "%VSPATH%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 (
  echo error: failed to initialize MSVC environment ^(vcvars64.bat^).
  exit /b 1
)

rem ---------------- 2. CMake ----------------
set "CMAKE_EXE="
for /f "delims=" %%c in ('where cmake 2^>nul') do if not defined CMAKE_EXE set "CMAKE_EXE=%%c"
if not defined CMAKE_EXE if exist "%VSPATH%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe" set "CMAKE_EXE=%VSPATH%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
if not defined CMAKE_EXE if exist "%ProgramFiles%\CMake\bin\cmake.exe" set "CMAKE_EXE=%ProgramFiles%\CMake\bin\cmake.exe"
if not defined CMAKE_EXE (
  echo error: cmake not found. Install CMake or the Visual Studio CMake component.
  exit /b 1
)

rem ---------------- 3. Qt5 (MSVC) ----------------
if not defined QTDIR (
  for %%r in ("C:\Qt" "D:\Qt" "%USERPROFILE%\Qt") do (
    if not defined QTDIR if exist "%%~r" (
      for /d %%d in ("%%~r\5.15.2\msvc*_64" "%%~r\5.15.*\msvc*_64" "%%~r\5.12.*\msvc*_64") do (
        if not defined QTDIR if exist "%%~d\lib\cmake\Qt5\Qt5Config.cmake" set "QTDIR=%%~d"
      )
    )
  )
)
if not defined QTDIR (
  echo error: Qt5 for MSVC not found. Set QTDIR, e.g. set QTDIR=C:\Qt\5.15.2\msvc2019_64
  exit /b 1
)
rem strip trailing slash/backslash so it does not escape the closing quote of -DCMAKE_PREFIX_PATH
if "%QTDIR:~-1%"=="\" set "QTDIR=%QTDIR:~0,-1%"
if "%QTDIR:~-1%"=="/" set "QTDIR=%QTDIR:~0,-1%"
if not exist "%QTDIR%\lib\cmake\Qt5\Qt5Config.cmake" (
  echo error: "%QTDIR%" does not look like a Qt5 MSVC installation ^(Qt5Config.cmake missing^).
  exit /b 1
)
echo [1/4] Qt5:   %QTDIR%
echo [1/4] MSVC:  %VSPATH%

rem ---------------- 4. CUDA (optional) ----------------
set "GPU_FLAG=ON"
if defined NO_GPU set "GPU_FLAG=OFF"
set "NVCC="
if "%GPU_FLAG%"=="ON" (
  if defined CUDA_PATH if exist "%CUDA_PATH%\bin\nvcc.exe" set "NVCC=%CUDA_PATH%\bin\nvcc.exe"
  if not defined NVCC (
    for /f "delims=" %%d in ('dir /b /ad /o-n "%ProgramFiles%\NVIDIA GPU Computing Toolkit\CUDA\v*" 2^>nul') do (
      if not defined NVCC if exist "%ProgramFiles%\NVIDIA GPU Computing Toolkit\CUDA\%%d\bin\nvcc.exe" set "NVCC=%ProgramFiles%\NVIDIA GPU Computing Toolkit\CUDA\%%d\bin\nvcc.exe"
    )
  )
  if defined NVCC (
    for %%n in ("%NVCC%") do set "CUDA_BIN=%%~dpn"
    set "PATH=!CUDA_BIN!;!PATH!"
  ) else (
    echo [2/4] CUDA:  not found, GPU engines will be skipped
  )
)
if defined NVCC (
  if not defined ARCH (
    for /f "usebackq tokens=*" %%a in (`nvidia-smi --query-gpu=compute_cap --format=csv,noheader 2^>nul ^| findstr /r "^[0-9][0-9]*\.[0-9]"`) do if not defined ARCH set "ARCH=%%a"
    if defined ARCH set "ARCH=!ARCH:.=!"
  )
  if not defined ARCH set "ARCH=86"
  echo [2/4] CUDA:  !NVCC! ^(arch=!ARCH!^)
  set "CUDACXX=!NVCC!"
  set "CUDA_ARCH_ARG=-DCMAKE_CUDA_ARCHITECTURES=!ARCH!"
)

set "CPU_FLAG=ON"
if defined NO_CPU set "CPU_FLAG=OFF"

rem ---------------- 5. Configure ----------------
if defined CLEAN if exist "%BUILD_DIR%" rmdir /s /q "%BUILD_DIR%"
echo [3/4] Configuring ...
"%CMAKE_EXE%" -S "%ROOT%" -B "%BUILD_DIR%" -A x64 "-DCMAKE_PREFIX_PATH=%QTDIR%" "-DPS_BUILD_GPU=%GPU_FLAG%" "-DPS_BUILD_CPU=%CPU_FLAG%" %CUDA_ARCH_ARG% %EXTRA_CMAKE_ARGS%
if errorlevel 1 (
  echo error: cmake configure failed.
  exit /b 1
)

rem ---------------- 6. Build ----------------
echo [4/4] Building ^(%BUILD_TYPE%^) ...
"%CMAKE_EXE%" --build "%BUILD_DIR%" --config "%BUILD_TYPE%" --parallel
if errorlevel 1 (
  echo error: build failed.
  exit /b 1
)

rem ---------------- 7. Qt deployment (default on; disable with --no-deploy) ----------------
if "%DEPLOY%"=="1" (
  set "WINDEPLOY=%QTDIR%\bin\windeployqt.exe"
  if not exist "!WINDEPLOY!" (
    echo warning: windeployqt.exe not found in "%QTDIR%\bin", skipping deployment.
  ) else (
    echo Deploying Qt runtime with windeployqt ...
    for %%e in (
      "%ROOT%\physics-simulator.exe"
      "%ROOT%\programs\nbody-gravity\qt\nbody-gravity.exe"
      "%ROOT%\programs\nbody-gravity\qt\nbody-gravity-cpu.exe"
      "%ROOT%\programs\micro-particles\qt\micro-particles.exe"
      "%ROOT%\programs\micro-particles\qt\micro-particles-cpu.exe"
      "%ROOT%\programs\fluid-particles\qt\fluid-particles.exe"
      "%ROOT%\programs\fluid-particles\qt\fluid-particles-cpu.exe"
      "%ROOT%\programs\math-toolbox\qt\math-toolbox.exe"
      "%ROOT%\programs\math-toolbox\qt\math-toolbox-cpu.exe"
    ) do (
      if exist %%e "!WINDEPLOY!" --release --no-translations %%e >nul
    )
  )
)

echo.
echo Done. Outputs:
echo   %ROOT%\physics-simulator.exe
echo   %ROOT%\programs\nbody-gravity\qt\nbody-gravity.exe        ^(GPU, if CUDA found^)
echo   %ROOT%\programs\nbody-gravity\qt\nbody-gravity-cpu.exe    ^(CPU^)
echo   %ROOT%\programs\micro-particles\qt\micro-particles.exe    ^(GPU, if CUDA found^)
echo   %ROOT%\programs\micro-particles\qt\micro-particles-cpu.exe ^(CPU^)
echo   %ROOT%\programs\fluid-particles\qt\fluid-particles.exe        ^(GPU, if CUDA found^)
echo   %ROOT%\programs\fluid-particles\qt\fluid-particles-cpu.exe   ^(CPU^)
echo   %ROOT%\programs\math-toolbox\qt\math-toolbox.exe         ^(GPU, if CUDA found^)
echo   %ROOT%\programs\math-toolbox\qt\math-toolbox-cpu.exe     ^(CPU + SLEEF^)
echo.
echo Note: Qt runtime DLLs were deployed next to the exes; the programs can be launched directly.
exit /b 0

:usage
echo Usage: build.bat [--deploy ^| --no-deploy] [--clean]
exit /b 0
