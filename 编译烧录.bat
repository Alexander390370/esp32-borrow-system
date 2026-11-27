@echo off
chcp 936 >nul
title 设备借用管理系统 - 编译烧录
echo ============================================================
echo   ESP32-C6 固件编译与烧录
echo ============================================================
echo.

set IDF_PATH=C:\esp\v5.5.5\esp-idf
set IDF_TOOLS_PATH=C:\Espressif

echo [1/4] 加载 ESP-IDF 环境...
call "%IDF_PATH%\export.bat" >nul 2>&1
if errorlevel 1 (
    echo [错误] ESP-IDF 环境加载失败
    echo 请确认 IDF 安装在 %IDF_PATH%
    pause
    exit /b 1
)

echo [2/4] 检测串口...
echo.
echo 当前可用串口：
mode | findstr "COM"
echo.

set /p COMPORT=请输入串口号（如 COM18）:

cd /d "%~dp001_固件源码"

echo.
echo [3/4] 编译...
idf.py build
if errorlevel 1 (
    echo [错误] 编译失败
    pause
    exit /b 1
)

echo.
echo [4/4] 烧录到 %COMPORT% ...
idf.py -p %COMPORT% flash
if errorlevel 1 (
    echo [错误] 烧录失败
    pause
    exit /b 1
)

echo.
echo ============================================================
echo   烧录成功！
echo ============================================================
echo.
set /p MON=是否打开串口监视器？(Y/N):
if /i "%MON%"=="Y" (
    idf.py -p %COMPORT% monitor
)

pause
