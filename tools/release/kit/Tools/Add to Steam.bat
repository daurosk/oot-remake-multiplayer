@echo off
rem Adds Squadala to your Steam library as a non-Steam game (docs\SETUP.md, "Start from Steam"): one entry that starts
rem "Start Squadala.bat" of this kit, for the Steam overlay and screenshots. Steam must be closed (it asks). Run it again
rem after moving the kit folder: the entry follows. PSModulePath cleared, as Start Squadala.bat (a PowerShell 7 parent). It changes nothing it cannot check, and then says the steps by hand.
setlocal & set "PSModulePath=" & if not exist "%~dp0..\Squadala files\scripts\steam-shortcut.ps1" (echo Squadala files\scripts\steam-shortcut.ps1 is missing beside the Tools folder.& pause & exit /b 1) else powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0..\Squadala files\scripts\steam-shortcut.ps1" & pause
