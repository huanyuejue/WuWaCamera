@echo off
setlocal
cd /d "%~dp0..\.." || exit /b 1
if not exist build-movement mkdir build-movement
for %%T in (ActionAnchorTests MovementReplay) do (
    cl /nologo /utf-8 /EHsc /std:c++latest /MT /Isource/project/dev/desktop/native-inspection/inprocess tests/movement/%%T.cpp /Fobuild-movement/%%T.obj /Febuild-movement/%%T.exe || exit /b 1
    build-movement\%%T.exe >build-movement\%%T.txt || exit /b 1
)
pwsh -NoProfile -Command "if ((Get-FileHash build-movement/MovementReplay.txt).Hash -ne 'FF938D511DB23CEA3B325232A8F6C9F999450321EDF15B34C0DCD7151917B841') { throw 'Movement replay differs from hover.6' }"
exit /b %errorlevel%
