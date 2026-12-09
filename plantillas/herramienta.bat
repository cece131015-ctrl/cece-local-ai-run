@echo off
rem {{NOMBRE}} · {{HERRAMIENTA}} (CMD de Windows) - plugin de cece-local-ai-run
rem Entrada: la primera línea de stdin (JSON o la salida del paso anterior).  Salida: lo que escribas con echo.
rem La expansión retardada (!entrada!) evita que &, | o > del texto se ejecuten como órdenes.
rem Sin «chcp 65001»: con él, «set /p» lee vacío si la entrada tiene acentos; sin él, los bytes UTF-8 pasan tal cual.
setlocal EnableDelayedExpansion
set "entrada="
set /p entrada=
echo(CMD recibió: !entrada!
