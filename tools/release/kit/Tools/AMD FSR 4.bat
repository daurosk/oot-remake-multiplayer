@echo off
rem Windows PowerShell 5.1 must not get a PowerShell 7 parent's module list: it then finds no Get-FileHash.
setlocal & set "PSModulePath="
rem AMD FSR 4 and its native AA for the co-op game (AMD Radeon graphics cards, RX 6000 and newer).
rem Longshot 4 kits (0.14.0 on): Squadala's own Longshot builder downloads AMD's files and builds the game again
rem with it (about 3 minutes; Start Squadala.bat once first). The license is asked here once; Squadala's profile
rem keeps it for every later start and update. Then: in the game, Graphics, Upscaler: AMD FSR 4 (or AMD FSR 4 Native AA).
rem Off again: "AMD FSR 4.bat" -NoFsr4
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0..\Squadala files\scripts\upscaler.ps1" -Fsr4 %*
pause
