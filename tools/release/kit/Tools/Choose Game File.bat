@echo off
rem Picks another game file (.nup) for Squadala: the .nup files found on this PC in a numbered list, or one dragged in
rem (docs\SETUP.md, "A new game file"). It runs Start Squadala.bat -ChooseGame: the game is built from the one chosen,
rem and that one is kept for the next starts. Enter alone with nothing found keeps the one you have.
if not exist "%~dp0..\Start Squadala.bat" (echo Start Squadala.bat is missing beside the Tools folder.& pause & exit /b 1) else call "%~dp0..\Start Squadala.bat" -ChooseGame %*
