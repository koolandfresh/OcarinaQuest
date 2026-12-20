# License scope

TriAevum is a mixed-provenance work. This file describes scope; it is not a
license for Nintendo software, third-party mods or any other material whose
copyright is owned by somebody else.

## Modified version (OcarinaQuest)

This repository is a modified version of TriAevum, published as OcarinaQuest.
The modifications were made in November and December 2026, starting from
TriAevum revision `fffaba0b450baae3dfc0b74c46c64957970122f6`, and are licensed
under the same `GPL-3.0-or-later`; see `NOTICE`. The rest of this file is
TriAevum's license scope, changed only where this repository differs: the
iMMERSE module and TriAevum's `docs/` folder are not included. Where the text
says "TriAevum", it applies to this modified version as well, except for the
permissions granted solely to upstream. This tree omits the upstream
branding and phone overlay artwork.

## Repository code

Original TriAevum contributions are licensed under the GNU General Public
License, version 3 or (at your option) any later version
(`GPL-3.0-or-later`). The complete text is in `LICENSE`.

Existing component licenses and source-file notices remain in force. Adding a
root license does not relicense donor code. Executable product paths combine
the original contributions with GPL-2.0-or-later Azahar-derived code; that
code's "or later" option permits the combined product to be conveyed under
GPL-3.0-or-later. Permissively licensed components retain their MIT or BSD
notices and permissions.

Attribution is preserved through copyright headers, `THIRD_PARTY_NOTICES.md`
and the component license texts. These notices must remain with source and
binary distributions as required by their applicable licenses. This is not a
separate restriction on the freedoms granted by the GPL.

## Excluded material

No permission is granted here for:

- Nintendo ROMs, executable code, assets, firmware, keys, trademarks or other
  proprietary material;
- generated or translated title modules and decompiled title source;
- patches, textures or payloads from the TopScreen mod or another mod unless
  their respective author has granted redistribution permission. No file of
  SingleScreen is included; see `LICENSES/SingleScreen-3.0.md`;
- iMMERSE (MXAO by Pascal Gilcher), which this repository does not include;
  see [the note below](#not-included-the-immerse-module);
- the DLSS module, `runtime/three_ds_recomp/src/fast/dlss/`, and NVIDIA's DLSS
  SDK components it is built and distributed with; see
  [the exception below](#exception-the-dlss-module);
- proprietary SDKs, redistributable libraries or model files whose own terms
  do not permit inclusion.

The adopted precompiled release model explicitly permits catalogued translated
title modules and their corresponding translated source in the package. This
does not grant original-game rights or relicense them under TriAevum's GPL.
ROMs, extracted assets, keys, unapproved mod payloads and SDKs remain excluded.
Local ROM-derived Forge output is private user data, not runtime-licensed data.

## Not included: the iMMERSE module

TriAevum contains an optional module,
`runtime/three_ds_recomp/src/fast/immerse/`, that ports MXAO from Pascal
Gilcher's iMMERSE. All rights in it remain with its author, it is not under
the GPL, and TriAevum integrates it under the author's explicit permission,
granted exclusively to the TriAevum project; the permission does not pass to
recipients, forks or other projects, and TriAevum's own terms require anyone
else to omit the directory.

This repository omits it: the directory, its precompiled programs, its
license copies and its build option (`THREE_DS_RECOMP_ENABLE_IMMERSE`) are
removed, and builds of this repository must not ship a library built from it.
The module interface
`runtime/three_ds_recomp/module_interface/triaevum/immerse_module.h` (MIT) and
the GPL loader and settings code that remain are TriAevum's own and contain no
iMMERSE code. The runtime is complete without the module and gives every
feature except MXAO.

## Exception: the DLSS module

The directory `runtime/three_ds_recomp/src/fast/dlss/` is excluded from the
GPL grant above. It is the only part of TriAevum that links NVIDIA's NGX SDK,
and its `LICENSE.md` states the terms and the boundary:

- TriAevum's integration code in it is licensed under the MIT License;
- NVIDIA's NGX SDK library linked into it, and NVIDIA's DLSS runtime
  (`nvngx_dlss.dll`, `libnvidia-ngx-dlss.so.<version>`) distributed beside it,
  remain NVIDIA's, under the NVIDIA RTX SDKs licence that packages reproduce
  as `LICENSES/NVIDIA-DLSS-SDK-LICENSE.txt`. Neither this file nor the GPL
  grants any right in them.

The module is a separate shared library (`triaevum_dlss.dll`,
`libtriaevum_dlss.so`) that links nothing of TriAevum. The GPL runtime links
nothing of NGX and reaches the module only through
`runtime/three_ds_recomp/module_interface/triaevum/dlss_module.h`, which the
maintainer licenses under MIT so that the module may implement it. The runtime
is complete without the module: building with
`THREE_DS_RECOMP_ENABLE_DLSS_MODULE=OFF`, or leaving the module or NVIDIA's
runtime out, gives every feature except DLSS. The release audit rejects any
other packaged binary that contains NGX code.

## Release review

The technical separation and automated audit reduce accidental inclusion; they
do not determine whether a particular user's extraction, translation or use is
lawful. TriAevum's maintainer recorded a legal-review approval for TriAevum's
own releases in TriAevum's documentation
(`docs/TRIAEVUM_RELEASE_APPROVAL_RECORD.md`, not included here); it does not
cover this modified version. Every technical and compliance gate in
`tools/triaevum_release/release_readiness.json` must be complete before public
packaging is enabled.
