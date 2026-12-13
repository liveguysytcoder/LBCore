@echo off
rem Starts LBCore from the folder this file is in and keeps the window open afterwards,
rem so an error message can still be read. Put it next to LBCore.exe and double-click it.
setlocal
cd /d "%~dp0"
title LBCore server

if exist "LBCore.exe" goto run
echo LBCore.exe was not found in:
echo   %CD%
echo Put start.bat in the same folder as LBCore.exe.
echo.
pause
exit /b 1

:run
LBCore.exe
set "LBCORE_EXIT=%ERRORLEVEL%"
echo.
echo LBCore stopped (exit code %LBCORE_EXIT%).
echo The log of this run is lbcore.log.txt in:
echo   %CD%
echo.
pause
exit /b %LBCORE_EXIT%
