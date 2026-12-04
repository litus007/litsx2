# Litsx2

Emulador de PlayStation 2 per a Windows, amb la interfície en català.

Litsx2 és un fork de [PCSX2](https://github.com/PCSX2/pcsx2) amb el nom, la marca i la traducció
al català. Emula el maquinari de la PS2 combinant intèrprets i recompiladors de CPU MIPS amb una
màquina virtual que gestiona l'estat del maquinari i la memòria del sistema, cosa que permet jugar
als jocs de PS2 a l'ordinador amb funcions addicionals (augment de resolució, guardats d'estat,
xarxa local, RetroAchievements, etc.).

## Requisits

- Windows 10/11 de 64 bits.
- Una BIOS extreta d'una consola PS2 pròpia. No se n'inclou cap.
- Targeta gràfica amb suport per a Vulkan, Direct3D 11/12 o OpenGL.

## Compilació

Cal CMake, Ninja, Visual Studio 2022 (C++), Qt 6 i les dependències que es descarreguen a `deps/`:

```
configure.bat
build.bat
```

L'executable queda a `build/litsx2-qt/litsx2.exe`. Les traduccions es generen a
`bin/translations` i cal copiar `bin/resources`, `bin/translations` al costat de l'executable
perquè la interfície es mostri en català.

## Paquet portable

Descomprimeix `Litsx2-portable.zip` i executa `litsx2.exe`. El paquet inclou un `portable.txt`,
de manera que la configuració, les targetes de memòria i les partides es desen dins la mateixa
carpeta.

## Llicència i crèdits

Litsx2 deriva de PCSX2, © 2002-2025 PCSX2 Dev Team, i es distribueix sota la mateixa llicència
LGPL-3.0. Els avisos de copyright i de llicència originals es mantenen intactes a cada fitxer
font, tal com exigeix la llicència.
