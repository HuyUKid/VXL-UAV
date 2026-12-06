@echo off
chcp 65001 >nul
echo ============================================================
echo   UAV-2 STAGE 5 BENCHMARK - TU DONG CAP NHAT CSV & BIEU DO
echo ============================================================
C:\Espressif\python_env\idf5.4_py3.11_env\Scripts\python.exe "%~dp0tools\run_benchmark.py" %*
echo.
pause
