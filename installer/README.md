# Windows installer

`installer.nsi` (NSIS 3) packs `dist/CellNative/`, laid out as:

    dist/CellNative/CellNative.exe     launcher/launcher.c, built with MinGW (windres launcher.rc first)
    dist/CellNative/python/            the Python 3.12 embeddable package, with Tcl/Tk and Pillow added
    dist/CellNative/app/               this repo's converter files plus bundle/ and player/ (with classes.dex)
    dist/CellNative/THIRD-PARTY.txt    the licenses in ../THIRD-PARTY.md

Then `makensis installer.nsi` writes `out/CellNative-Setup-<version>.exe`. Keep `VERSION` in sync with
`APP_VERSION` in cellnative.py.
