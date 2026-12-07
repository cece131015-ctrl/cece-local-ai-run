@echo off
rem Doble clic o desde la terminal: compila e instala cece-local-ai-run (ver instalar.ps1).
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0instalar.ps1" %*
pause
