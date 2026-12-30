# Notices

LeonidaWalker is under the [MIT licence](LICENSE). Parts of it come from others:

## OpenVI

The lists of names in `data` (`rpf9_names.tsv`, `pso_names.json`, `bone_names.tsv`, `ptfx_behaviour_members.tsv`) are OpenVI's, unchanged.

The readers of the game's files (`src/formats/rpf9.*`, `src/formats/pres.h`, `src/formats/pso.cpp`, `src/formats/readers.cpp`, `src/formats/decode.h`, `src/formats/texdict.*`, and parts of `src/ui/service.cpp`,
`src/materials/native_mesh.cpp`, `src/world/world_index.cpp`, `src/materials/special.cpp`, `src/render/effects.cpp`) and the scripts in `tools/python_reference` are derived from or built on
[OpenVI](https://github.com/PhialsBasement/OpenVI) by Phial. The author allowed derivations to be published, asking for a link back to OpenVI. OpenVI itself carries
no licence: for its own code ask its author, and keep the link.

## AMD addrlib

The texture layout rules in `src/formats/texdict.cpp` come, by way of OpenVI, from AMD's addrlib:

> Copyright (c) Advanced Micro Devices, Inc. All rights reserved.
>
> Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated documentation files (the "Software"), to deal in the
> Software without restriction, including without limitation the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software,
> and to permit persons to whom the Software is furnished to do so, subject to the following conditions:
>
> The above copyright notice and this permission notice shall be included in all copies or substantial portions of the Software.
>
> THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
> PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE COPYRIGHT HOLDER(S) OR AUTHOR(S) BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN
> ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

## Dear ImGui, bcpack-rs

See `third_party/imgui/LICENSE.txt` and the licence files in `third_party/bcpack-rs`.
