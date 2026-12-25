# axcdi

Windows x64 Susie archive plug-in for listing and extracting files from
ISO9660 and Joliet filesystems in CCD, CDI, CUE+BIN, MDS+MDF, NRG, ISO,
optical CHD (CD-ROM, DVD-ROM and GD-ROM), and Dreamcast GDI images.
The ANSI and Unicode Susie APIs expose file names, sizes and recording times.
CD-DA tracks are listed as `TrackNN.wav` and exported as 44.1 kHz,
16-bit stereo PCM starting at index 01, excluding the track pregap.
Multi-track discs and GD-ROMs also list data tracks as `TrackNN.bin`
and group their filesystem entries under `TrackNN\`.

ISO9660 associated files, such as Macintosh resource forks, are listed and
extracted with an `.associated` suffix. For example, `ACCESS.HLP.associated`
can be extracted alongside `ACCESS.HLP` without a filename collision.

## Build

Use the MSYS2 UCRT64 GCC toolchain with GLib, gettext, pkgconf, CMake and Ninja.
Initialize the pinned submodules and build from the repository root:

```powershell
git submodule update --init --recursive
# Adjust this path for your MSYS2 installation.
$env:PATH = 'C:\opt\msys64\ucrt64\bin;' + $env:PATH
cmake -S . -B build -G Ninja -DCMAKE_C_COMPILER=gcc -DCMAKE_CXX_COMPILER=g++ -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

The build uses libmirage from `third_party/cdemu/libmirage` and libchdr
from `third_party/libchdr`.

The build produces `build/axcdi.sph`. The libmirage core, its parsers,
libchdr, GLib and the related runtime libraries are statically linked. Deploy the SPH
alone. Use a fresh build directory when upgrading a previous dynamic build.
To test with runsph, provide the path to your own disc image:

```powershell
runsph.exe .\build\axcdi.sph 'C:\images\disc.cue'
runsph.exe .\build\axcdi.sph 'C:\images\disc.cue' -e output Track02.wav
runsph.exe -t .\build\axcdi.sph 'C:\images\disc.cue'
```

Open descriptor-backed images through the CCD, CUE, GDI or MDS file and keep
the companion files together. An MDF path also works with a same-name MDS.
The plug-in reads images from disk and supports extraction to disk or memory.
HDD CHDs, UDF-only filesystems, Rock Ridge extensions, and archive memory
input are outside the supported scope. Keep third-party notices and follow
the upstream license terms when redistributing the build.
See [libmirage's license](https://github.com/cdemu/cdemu/blob/3b3bb8ca01f48233cc04902a0fafe60308f3961e/libmirage/COPYING).
