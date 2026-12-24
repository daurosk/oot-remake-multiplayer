@echo off
rem Windows PowerShell 5.1 must not get a PowerShell 7 parent's module list: it then finds no Get-FileHash.
setlocal & set "PSModulePath="
rem "Report a problem" (Squadala.exe's button; a double-click works too): a small window asks what went wrong and sends it,
rem masked, to the Squadala! team when you press Send; nothing before that (docs\problem-reports.md).
rem Whole logs for a /bugreport on Discord: collect-logs.cmd.
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0player-report.ps1" -PlayerForm
