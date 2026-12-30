# Contributing

Found a bug, or something that does not look like it does in the game? Help is welcome.

- **You can fix it:** open a pull request.
- **You cannot, or are not sure:** open an [issue](https://github.com/Atlantic1929/LeonidaWalker/issues/new/choose). A good report is just as useful.

## Pull requests

1. Fork the repository and make a branch.
2. Build with `build.bat` (see [README](README.md#build)) and check your change in the program.
3. Keep one pull request to one thing. For something big, open an issue first so that nobody works for nothing.
4. Say what was wrong, what you changed and how you checked it. For anything visible, add a picture from before and after, at the same camera.

The camera is the text at the top left of the world view, such as `--world-cam -744,-1165,11,355,-46`: starting the program with it brings anyone to the same place.

How things look is taken from the game's own data and shaders where possible. If something is a guess, say so in the pull request;
[docs/TECHNICAL.md](docs/TECHNICAL.md) lists what is known and what is still a stand-in; [docs/CODE_MAP.md](docs/CODE_MAP.md) says where in the source to look.

GitHub builds every pull request by itself and starts the result once, without the game; the finished program lies with the run, under "Artifacts".

An accepted change may be put in by hand rather than with the merge button, because this repository is made from a working copy. You are named as the author either way.

## Never put these in an issue or a pull request

- Files of the game, or anything taken out of them (models, textures, archives, tables of contents, sound)
- Keys, key packages, `crypt.cfg`, addresses in the game's program file
- Code that decrypts the game's files, or gets around its licence check or copy protection
- Leaked source code, or code whose licence does not allow it

Pictures of LeonidaWalker's own window are fine. Look at them first: paths in the settings window can show your user name.

## Licence

What you contribute is under the [MIT licence](LICENSE), like the rest. If part of it comes from another project, name the project and its licence.
