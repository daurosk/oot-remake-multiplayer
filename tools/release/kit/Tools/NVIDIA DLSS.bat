@echo off
rem Windows PowerShell 5.1 must not get a PowerShell 7 parent's module list: it then finds no Get-FileHash.
setlocal & set "PSModulePath="
rem NVIDIA DLSS and DLAA for the co-op game (NVIDIA RTX graphics cards).
rem Longshot 4 kits (0.14.0 on): Squadala's own Longshot builder downloads NVIDIA's files and builds the game again
rem with it (about 3 minutes; Start Squadala.bat once first). The license is asked here once; Squadala's profile
rem keeps it for every later start and update. Then: in the game, Graphics, Upscaler: NVIDIA DLSS. Never share the game folder afterwards (NVIDIA's files).
rem Off again: "NVIDIA DLSS.bat" -NoDlss
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0..\Squadala files\scripts\upscaler.ps1" -Dlss %*
pause
