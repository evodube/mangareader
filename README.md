# Manga Reader

An F4SE plugin for Fallout 4 that lets you read your own manga in the game. Read a manga in the Pip-Boy
([Manga Collector](https://www.nexusmods.com/fallout4)'s volumes, or any book named `<Series> Vol. <number>`) and its
pages open in a full-screen reader, if its CBZ file is in `Data\MangaReader`. A library key (Home) lists the manga
you're carrying.

- One DLL for Old-gen (1.10.163), Next-gen and Anniversary Edition (Dear-Modding CommonLibF4, Address Library)
- CBZ (zip) files or folders of pictures: JPG, PNG, WEBP, GIF, BMP, TIFF (Windows' own decoders)
- Two-page spreads (cover alone, wide pages alone, "shift pairs"), right-to-left by default
- Zoom with the wheel where the cursor points, drag to move; full-size pages load when you zoom in
- Remembers the page of every volume
- Keyboard, mouse and Xbox-style controllers
- Translatable: `Data\F4SE\Plugins\MangaReader\Lang\<language>.json` (see TRANSLATING.txt)

## Files

```
Data\MangaReader\Frieren Beyond Journey's End\Vol 01.cbz
```

## Building

GitHub Actions builds it on every push to main (`xmake build MangaReader`); the package goes to the `dist` branch and
the run's artifacts. Locally: `xmake f -m releasedbg && xmake build MangaReader`.

The parts that don't need the game (book and file names, CBZ reading, page pairing, progress) have tests:
`sh tests/run.sh` (g++, with a miniz checkout in /tmp/miniz). `python tools/make_lang.py` rewrites `en.json` from
`src/Strings.inc`.

## Licence

GPL-3.0 with CommonLibF4's Modding Exception and Linking Exception (LICENSE.txt, EXCEPTIONS.txt).
Third-party code and fonts: THIRD-PARTY-NOTICES.txt.
