@echo off
rem Opens the build window. Nothing to type.
start "" powershell -NoProfile -STA -WindowStyle Hidden -ExecutionPolicy Bypass -File "%~dp0launcher.ps1"
