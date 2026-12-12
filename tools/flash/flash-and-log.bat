@echo off
chcp 65001 >nul
setlocal
rem Kobi OS 一键全新安装 + 抓串口日志（r4.3.1）。用法：flash-and-log.bat COM3
cd /d "%~dp0"
set PORT=%1
if "%PORT%"=="" (
  echo 用法：flash-and-log.bat COM3   （端口号见 设备管理器 ^> 端口）
  set /p PORT=请输入串口号（例如 COM3）：
)
if "%PORT%"=="" goto :eof
set PY=
where py >nul 2>nul && set PY=py -3
if not defined PY ( where python >nul 2>nul && set PY=python )
if not defined PY (
  echo 没找到 Python。请先安装 Python 3.8 以上（https://www.python.org/downloads/ ，安装时勾选 Add python.exe to PATH），
  echo 再执行：python -m pip install -U "esptool>=5" pyserial
  pause & goto :eof
)
%PY% -c "import serial, esptool" >nul 2>nul
if errorlevel 1 (
  echo 缺少依赖，请先执行：
  echo     %PY% -m pip install -U "esptool>=5" pyserial
  echo 国内网络慢可加：-i https://pypi.tuna.tsinghua.edu.cn/simple
  pause & goto :eof
)
echo ===== 第 1 步：全擦 → 烧 merged.bin → 复位 → 抓 60 秒启动日志 =====
%PY% flash_and_log.py %PORT% --seconds 60 --name boot-log
if errorlevel 1 ( pause & goto :eof )
echo.
echo ===== 第 2 步（建议）：性能日志 =====
echo 在设备上打开「设置 ^> 诊断」页，打开「串口性能日志」开关；
echo 然后按回车开始抓 60 秒：期间桌面静置 10 秒、拖动 Kobi 10 秒、连续进出 3 个应用。
pause
%PY% flash_and_log.py %PORT% --log-only --no-reset --seconds 60 --name perf-log
echo.
echo ===== 第 3 步（可选）：冷启动日志（拔插 USB 后屏幕不亮时请做）=====
set /p CB=要抓冷启动日志吗？输入 y 回车，直接回车跳过：
if /i "%CB%"=="y" %PY% flash_and_log.py %PORT% --log-only --wait-replug --seconds 20 --name coldboot-log
echo.
echo 完成。请把本目录里的 boot-log-*.txt、perf-log-*.txt（以及 coldboot-log-*.txt）发回来。
pause
