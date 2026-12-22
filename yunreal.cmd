@echo off
rem yunreal CLI (item 222): yunreal setup --packs tts | --list | --status | --verify | --clean-cache [all]
python -P "%~dp0scripts\yunreal.py" %*
exit /b %ERRORLEVEL%
