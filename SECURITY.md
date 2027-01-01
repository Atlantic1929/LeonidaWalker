# Security

Only the [latest release](https://github.com/Atlantic1929/LeonidaWalker/releases/latest) gets fixes.

## What counts

LeonidaWalker runs on your own computer and opens files. A security problem is, for example, a texture pack or archive made so that opening it runs someone else's
code, or the program writing where it should not. A plain crash or a wrong picture is an ordinary bug: please open an
[issue](https://github.com/Atlantic1929/LeonidaWalker/issues/new/choose).

Problems of the game, its servers or its copy protection do not belong here.

## How to report

Please not in a public issue. Use **Report a vulnerability** on the [Security page](https://github.com/Atlantic1929/LeonidaWalker/security) of this repository; only
I can read that. Say which version it is, what happens and how to see it again. Attach no game files and no keys.

I do this in my spare time, so an answer can take some days.

## Is my download the real one?

Download only from the [releases page](https://github.com/Atlantic1929/LeonidaWalker/releases). Each release names the SHA-256 of its zip and links to the log of the
GitHub build that made it. To compare, in PowerShell:

```
Get-FileHash LeonidaWalker-0.4.0-win64.zip
```

The program is not signed, so Windows may warn before the first start.
