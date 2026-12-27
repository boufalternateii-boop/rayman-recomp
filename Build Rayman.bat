@echo off
rem Opens the build window. Nothing to type.
if exist "%~dp0RaymanRecomp.exe" (start "" "%~dp0RaymanRecomp.exe") else (start "" powershell -NoProfile -STA -WindowStyle Hidden -ExecutionPolicy Bypass -File "%~dp0launcher.ps1")
