@echo off
pyw -3 "%~dp0analyzer_compare.py"
if errorlevel 1 (
    echo Python Launcher ^(pyw.exe^) が見つからないか、Python 3を起動できませんでした。
    echo Python 3をインストールしてから、もう一度実行してください。
    pause
)
