@echo off
chcp 936 >nul
title 设备借用管理系统 - 服务端
echo ============================================================
echo   实训室设备借用管理系统 - PC 服务端
echo ============================================================
echo.

cd /d "%~dp002_服务端"

REM 找 Python
set PY=
if exist "C:\Users\34246\AppData\Local\Programs\Python\Python312\python.exe" (
    set PY=C:\Users\34246\AppData\Local\Programs\Python\Python312\python.exe
) else (
    where python >nul 2>&1
    if not errorlevel 1 set PY=python
)

if "%PY%"=="" (
    echo [错误] 找不到 Python
    echo 请安装 Python 3.8+ 或修改本脚本里的路径
    pause
    exit /b 1
)

echo [1/2] Python: %PY%
echo [2/2] 启动服务端...
echo.

"%PY%" server.py

pause
