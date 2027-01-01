@echo off
rem A double click makes a drive of the memory card in a paired N-Gage.
rem What drive.py takes can be given here, too.
title The N-Gage as a drive
py -3 -c "" >nul 2>nul && set "PYTHON=py -3" && goto drive
python -c "" >nul 2>nul && set "PYTHON=python" && goto drive
echo This needs Python 3.9 or newer: https://www.python.org/downloads/
goto end
:drive
%PYTHON% "%~dp0drive.py" %*
:end
pause
