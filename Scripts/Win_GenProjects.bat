@echo off
pushd %~dp0\..\
powershell -NoProfile -ExecutionPolicy Bypass -Command ". '%~dp0CMakeTools.ps1'; Invoke-TomCatCMakeConfigure -RepositoryRoot '%CD%' -Force"
popd
PAUSE
