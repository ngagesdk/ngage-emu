@echo off
rem A double click brings Linux on a paired N-Gage up to the newest version.
rem What update.py takes can be given here, too, or dropped on this file.
title Linux for the N-Gage
py -3 -c "" >nul 2>nul && set "PYTHON=py -3" && goto update
python -c "" >nul 2>nul && set "PYTHON=python" && goto update
echo This needs Python 3.9 or newer: https://www.python.org/downloads/
goto end
:update
%PYTHON% "%~dp0update.py" %*
:end
pause
