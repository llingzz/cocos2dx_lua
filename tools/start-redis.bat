@echo off
cd /d "%~dp0..\assistserver\redis"
redis-server.exe ./redis.windows.conf
echo. & pause
