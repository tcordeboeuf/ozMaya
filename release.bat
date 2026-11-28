@echo off
rem release.bat - release of the package: python release.py [version] [--dest DIR] [--yes] (see release.py)
python "%~dp0release.py" %*
