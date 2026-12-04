@echo off

start main.exe
start /b powershell.exe -NoProfile -ExecutionPolicy RemoteSigned -File "./changeimage.ps1"

exit
