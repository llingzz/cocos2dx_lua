@echo off
set "ROOT=%~dp0.."
start "" "%ROOT%\simulator\win32\cocos2dx_lua.exe" -workdir "%ROOT%\game"
