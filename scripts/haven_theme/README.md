# Haven themes

Select **Mod Settings → Interface & Scale → Haven theme**, or set
`haven_theme = "spring"` under `[graphics]`. The choices are `default`, `winter`, `borg`, `bioluminescent`, `desert`,
`fall`, `summer`, `spring`, and `stargate`. Settings changes follow the mod's
**Save settings** preference. With saving off, edits last for the current session.
Returning to a Haven applies the selection without restarting the client.

On Windows, place an optional local MP3 named `haven_stargate.mp3` beside the profile's
TOML file. The track loops while visiting a Stargate Haven. The DLL contains no music.

## Building scenery

Run `python scripts/haven_theme/seasons.py` from the checkout to regenerate the original
seasonal models, palettes and particle images in `assets/haven_seasons`.
Run `python scripts/haven_theme/ocean.py` for the waterfront district, deck,
gate assembly and animated aperture. Both scripts use only the Python standard library.
The models use the same HVM1 format
as the Christmas meshes. All scenery assets are embedded in the DLL at build time.

Christmas uses the winter renderer and assets from [upstream PR 461](https://github.com/netniV/stfc-mod/pull/461)
at commit `52a7965`.

Each `make_<theme>.py` generates the textures and models of one theme into `assets/haven_<theme>`, which is built into
the mod. They use nothing from the game. The other scripts share code from `make_winter.py` and `shapes.py`. The Borg
theme's `sprites.dds` and winter's `flat_normal.dds` serve several themes. Run a script after changing it, and commit
the files it writes:

```sh
python3 -m venv .venv-haven
```

```sh
.venv-haven/bin/pip install -r scripts/haven_theme/requirements.txt
```

```sh
.venv-haven/bin/python scripts/haven_theme/make_winter.py
```

```sh
.venv-haven/bin/python scripts/haven_theme/make_borg.py
```

```sh
.venv-haven/bin/python scripts/haven_theme/make_bioluminescent.py
```

```sh
.venv-haven/bin/python scripts/haven_theme/make_desert.py
```

## Covers on buildings

The mod paints snow, plating, moss or sand on buildings, roads, rocks and plants itself, in `src/mod/haven/snow.cc`.
`bake.py` is the Python version the snow was made from. It is kept for trying out changes: the mod does not load its
output.

> [!IMPORTANT]
> Its output is repainted game artwork. Do not commit or share it.
