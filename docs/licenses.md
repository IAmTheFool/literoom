# Licenses and third-party dependencies

This page checks Literoom's license against every
dependency the plan adds, and the models it names. It was written on **2026-12-18** from the
projects' own license files where I could read them, and from other sources where I could not. Each
entry says which (see "How sure is each entry?").

**This is research, not legal advice.** I am not a lawyer. Licenses are contracts, a few of these
cases are genuinely unclear, and licenses can change between versions. Re-read the license of the
exact version you adopt, and ask a lawyer before you ship anything marked *Unclear* or *Blocked*.

The files that ship with the program are listed in [THIRD_PARTY_NOTICES.md](../THIRD_PARTY_NOTICES.md).

## 1. How to read this page

Literoom is under the **MIT license**. That is a *permissive* license: it lets anyone do almost
anything with the code if they keep the copyright notice. What you can add to an MIT program depends
on the license of the thing you add. Four kinds matter:

| Kind | Examples here | What it asks of you |
|---|---|---|
| **Permissive** | MIT, BSD, Apache-2.0, Boost, libtiff, public domain | Keep the copyright notice and license text with what you ship. Apache-2.0 and BSD-3 add small extra rules (listed per entry). |
| **Weak copyleft** | LGPL, CDDL, CC BY-SA (for data) | Changes to *that component* must be shared under the same license. Your own code can stay MIT if you combine them the way the license allows (for the LGPL: link the library dynamically so a user can replace it). |
| **Strong copyleft** | GPL | Linking it into the program would force the *whole program* under the GPL. Avoid entirely. |
| **Non-commercial** | CC BY-NC, NVIDIA Source Code License, "research only" | You may not use it in a product you distribute. These are the dangerous ones for a photo editor that ships models. |

A **model** has three layers, and each can have its own terms:

1. the **code** that defines it (an architecture in PyTorch, say);
2. the **weights**, the trained numbers you actually ship (the `.onnx` file);
3. the **training data**, which is not shipped but may carry its own restrictions.

A project can be MIT for its code and non-commercial for its weights (InsightFace, below). The weights'
license is what decides whether *you* may ship the file. The training data is a murkier, unsettled
question (section 4, "Training data").

Also: a **license label on a download page is not proof.** Model hubs show whatever the uploader typed,
re-exported ONNX copies often claim the upstream license without checking it, and one entry below
(Restormer) is labeled MIT on a mirror while its own repository says non-commercial. Always read the
license file in the project's own repository.

## Project policy

Decided on 2026-12-18: **everything Literoom's author writes is MIT**, LiteUI included
(`third_party/liteui/LICENSE`). What that means in practice:

- **MIT covers your code, not other people's.** Third-party components keep their own licenses, which
  no one can relicense. A shipped program that contains an LGPL library is still an MIT program: the
  library stays LGPL, and you ship its notice. Every MIT project works this way.
- **Keep third-party code out of the repository.** The repo stays all-MIT if libraries are fetched at
  build time and models are downloaded from a manifest, not copied into the tree. (Today the repo
  holds the MobileSAM models, covered by `models/LICENSE.txt`, and LiteUI's vendored Wayland glue,
  covered by the notices in its files.)
- **A dependency is acceptable only if a free, MIT, commercially redistributable program may ship it.**
  Permissive licenses (MIT, BSD, Apache-2.0, Boost, public domain, CC0) are fine. Weak copyleft (LibRaw,
  lensfun) is fine only as a **separate, dynamically linked library or separate data folder** with its
  notice. GPL is never acceptable.
- **Blocked and Unclear items are treated as unusable** until the question is settled in writing. That
  is the safe reading of "everything MIT": nothing in the program may carry a non-commercial limit.
- **Test fixtures:** files generated for Literoom are MIT like the rest of the repo. Downloaded files
  must be CC0 or public domain, with the source and license recorded in the fixture manifest.

## 2. Summary

| Verdict | Meaning |
|---|---|
| **Clear** | Permissive. Ship with the notice. |
| **Conditions** | Usable, but you must follow specific rules (listed). |
| **Blocked** | Non-commercial. Do not ship in a distributed product. |
| **Unclear** | The sources disagree or the question is open. Resolve it first. |

### Libraries 

| Dependency | License | Verdict |
|---|---|---|
| LibRaw | LGPL-2.1 **or** CDDL-1.0 (your choice) | Conditions |
| libtiff | libtiff license (BSD-style) | Clear. Used (always built in), notice in `licenses/libtiff-LICENSE.txt` |
| libwebp | BSD-3-Clause + patent grant | Clear. Used (with libwebpmux, always built in), notice in `licenses/libwebp-LICENSE.txt` |
| lensfun (library) | LGPL-3.0 | Conditions |
| lensfun lens database | CC BY-SA 3.0 | Conditions |
| SQLite | Public domain | Clear |
| ONNX Runtime | MIT | Clear |
| DirectML, CUDA, cuDNN | Microsoft / NVIDIA redistribution terms | Unclear (not read) |

### Models (MobileSAM today)

| Model | Planned use | Weights license | Verdict |
|---|---|---|---|
| MobileSAM | Object masks (**ships today**) | Apache-2.0 | Clear (notice was missing: fixed in this step) |
| Depth Anything V2 **Small** | Depth mask | Apache-2.0 | Clear |
| Depth Anything V2 Base / Large / Giant | Depth mask | CC-BY-NC-4.0 | **Blocked** |
| BiRefNet | Subject / background | MIT | Clear (see note) |
| U²-Net | Subject / background | Apache-2.0 | Clear (see note) |
| SegFormer (NVIDIA weights) | Sky / landscape | NVIDIA Source Code License, research only | **Blocked** |
| SCRFD (InsightFace weights) | Face detection | Non-commercial research only | **Blocked** |
| BiSeNet face parsing | Face parts | Code MIT; weights trained on a non-commercial dataset | Unclear |
| NAFNet | Denoise | MIT | Clear (secondary sources) |
| Restormer | Denoise | Academic Public License (non-commercial) | **Blocked** |
| LaMa (big-lama) | Remove | Apache-2.0 | Conditions (training data) |
| MI-GAN | Remove | MIT (separate weights license file) | Conditions (training data) |
| Real-ESRGAN | Super resolution | BSD-3-Clause (code) | Conditions (weights not read) |
| SwinIR | Super resolution | Apache-2.0 | Clear (secondary sources) |
| CLIP | Search, near-duplicates | Code MIT; weights license not stated on the hub | Unclear |

## 3. Libraries

### LibRaw (RAW decoding)

LibRaw is offered under **two licenses and you pick one**: the GNU LGPL version 2.1, or the CDDL
version 1.0 (stated on libraw.org and in its COPYRIGHT file). It also uses small pieces of other code:
Dave Coffin's dcraw (without its GPL-restricted parts), a BSD demosaic, a BSD X3F reader and parts of
Adobe's DNG SDK (MIT).

- **Use LibRaw's core only.** Most of the extra demosaic algorithms were moved by the LibRaw team into
  separate *LibRaw-demosaic-pack* projects whose names say GPL2 and GPL3. Do not add those: they would
  put the program under the GPL.
- **The LGPL route:** link LibRaw as a **shared library** (a DLL on Windows, a `.so` on Linux), include
  the LGPL text and a notice, and let users swap the library. Static linking is where the LGPL gets
  awkward for a closed or mixed program.
- **The CDDL route:** CDDL's copyleft is per *file*. If you modify LibRaw's own source files, those files
  stay CDDL and you publish them; your MIT code is untouched, and the executable may carry your own
  license as long as you do not restrict anyone's rights to the CDDL source. This is the easier route if
  you want to link LibRaw statically.
- LibRaw's authors say they do not guarantee the licensing stays the same in future versions. Pin the
  version and record it.
- An older release carried a data file under CC BY-SA 3.0 (`rawspeed_xmldata.cpp`). Check the file list of
  the version you pin.

*Verified from:* libraw.org ("About LibRaw"), the LibRaw GitHub README and a distribution's copyright file.

### libtiff

The libtiff license (Sam Leffler and Silicon Graphics): a permissive, BSD-style license. You may use,
copy, modify, distribute and sell it for any purpose; keep the copyright notices and this permission
notice with every copy, and do not use Sam Leffler's or Silicon Graphics' names in advertising without
permission. **Clear.**

*Verified from:* the SPDX entry and the license text as shipped in other projects.

### libwebp

BSD-3-Clause (Copyright Google Inc.): keep the notice and do not use Google's name to endorse your
product. It comes with an **additional patent grant**: Google licenses you its patents needed for the
WebM implementations, free and irrevocable, **except** that the grant ends if you start patent
litigation claiming that WebM infringes your patents. Not a practical risk for you, but know it is
there. **Clear.**

*Verified from:* the project's COPYING and PATENTS files (chromium.googlesource.com) and a distribution
copyright file.

### lensfun (lens correction)

Two licenses, for two different things:

- **The library is LGPL-3.0.** The command-line applications and the build system are GPL-3.0: do not
  copy those into Literoom; use only the library. As with LibRaw, **link it dynamically**, as the plan
  already says. lensfun also needs **GLib** (an LGPL library, which I did not check) for I/O and XML.
- **The lens database is CC BY-SA 3.0.** It is data, not code. You may ship it with attribution. If you
  *modify* database entries you ship, those changes must be shared under CC BY-SA too. Keep the database
  as separate, unmodified files in its own folder, with the attribution, so the share-alike does not
  reach the rest of the program. Whether using its values in computed corrections counts as an
  "adaptation" is exactly the kind of question for a lawyer; shipping it as a separate data folder avoids
  needing to answer.

*Verified from:* the lensfun README (code and database licenses, GLib requirement) and a distribution
copyright file.

### SQLite (catalog)

SQLite's authors have dedicated all of its code to the **public domain**. No notice is required. The
project is "open source, not open contribution": it does not take outside patches, which is how it
keeps the public-domain status. **Clear.** (If you ever need a paper record of that, the authors sell a
"Warranty of Title".)

*Verified from:* sqlite.org/copyright.html.

### ONNX Runtime and its execution providers

- **ONNX Runtime itself is MIT** (Copyright Microsoft). Already optional today; its license text is now
  shipped in `licenses/onnxruntime-LICENSE.txt`. Each release also contains a `ThirdPartyNotices.txt`
  listing what is built into the library: ship that too.
- **DirectML** (the Windows GPU path): the NuGet package label is MIT, but `DirectML.dll` is a separate
  Microsoft redistributable, and I did not read its own terms. Read them before bundling.
- **CUDA and cuDNN** (the NVIDIA path): these are NVIDIA's binaries under NVIDIA's license terms, not
  ONNX Runtime's MIT, and they are huge (hundreds of MB). Read NVIDIA's redistribution terms before
  bundling any of them. The simplest course is to **not bundle** them and let the CUDA provider work only
  when the user already has CUDA installed.

*Verified from:* the ONNX Runtime LICENSE file (GitHub) and NuGet package license pages. DirectML,
CUDA and cuDNN terms **not read**.

## 4. Models

### Training data

Weights are made by training on data, and some of the best-known datasets forbid commercial use: **Places2**
(used to train LaMa and MI-GAN), **CelebAMask-HQ** (BiSeNet face parsing) and others. Whether a dataset's
restriction passes through to the weights trained on it is **not settled law**, and the model authors'
own licenses (MIT, Apache) usually say nothing about it. I flag it where it applies and I do not claim to
resolve it. It is a risk to decide on knowingly, not a yes or no I can give you.

### MobileSAM (object masks) - ships today

**Apache-2.0** (I downloaded the upstream license file; it is the standard Apache 2.0 text). Apache-2.0
requires that anyone you give the work to **receives a copy of the license**. Before this audit your
repo shipped about 44 MB of MobileSAM files with only Literoom's MIT `LICENSE`, and the Windows
installer showed only that file. Fixed: `models/LICENSE.txt` now travels with the models. Not checked:
the terms of the data MobileSAM was trained on (it descends from Meta's Segment Anything, which has its
own dataset terms).

The ONNX files your README points to are in `nrl-ai/samexporter-onnx-models`. **That repository is
labeled `license: other`** because it also hosts Meta's SAM 3 under the separate *SAM License*. Only its
`mobile_sam` folder is Apache-2.0. Take files from that folder only, never the whole repository, and do not
use SAM 3 without reading the SAM License.

### Depth Anything V2 (depth mask)

The project's own README says: the **Small** model is Apache-2.0; the **Base, Large and Giant** models are
**CC-BY-NC-4.0**. Many mirrors and ONNX conversions label all sizes "Apache-2.0", which is wrong for three
of the four. Your plan's belief about this was correct. Use Small only, and check the size of every file
you download.

### BiRefNet and U²-Net (subject / background masks)

BiRefNet is **MIT** and U²-Net is **Apache-2.0**. Two cautions:

- The popular `rembg` tool is MIT, but **its default model (Bria RMBG) is CC BY-NC**. Using rembg's
  default is *not* using BiRefNet or U²-Net. Take the weights directly.
- BiRefNet's card names its training datasets but states no terms for them (the training-data question).

*Verified from:* secondary sources (model cards and licensing write-ups). Read the LICENSE file in each
repository when you adopt one.

### SegFormer (sky / landscape masks)

**Blocked.** NVIDIA's SegFormer is released under the NVIDIA Source Code License, which allows use "for
research or evaluation purposes only"; the README says so in as many words and points commercial users to
NVIDIA Research Licensing. This covers NVIDIA's pretrained weights (the Hugging Face cards show
`license: other` and link to that file), so the plan's "some SegFormer weights have restrictive terms"
was too mild: NVIDIA's are all restricted. The architecture is open (the Hugging Face Transformers
implementation is Apache-2.0), so you could train your own, but that is a large project.

*Verified from:* the NVlabs/SegFormer README.

### SCRFD and InsightFace (face detection)

**Blocked.** InsightFace's *code* is MIT, but its README says **all its pretrained models** (SCRFD,
RetinaFace, ArcFace) are **for non-commercial research purposes only**, and that commercial licensing is
by request. A candidate replacement is **YuNet** from OpenCV Zoo, which several sources list as MIT; that
needs checking in the OpenCV Zoo repository before you adopt it.

*Verified from:* the InsightFace README. YuNet's license is from secondary sources only.

### BiSeNet face parsing (face, skin, eyes, teeth, hair)

**Unclear.** The code (zllrunning/face-parsing.PyTorch) is MIT, but the usual weights were trained on
**CelebAMask-HQ**, whose own README says it is "available for non-commercial research purposes only" and
its software is "restricted to non-commercial research and educational purposes". Whether that binds the
weights is the open question from "Training data". This is the riskiest item in the plan's people-masks
step. Options: get legal advice; find a face-parsing model whose weights *and* training data are
permissive; or train your own on a permissively licensed dataset.

*Verified from:* the CelebAMask-HQ README; the code license from secondary sources.

### NAFNet and Restormer (denoise)

- **NAFNet is MIT** (Megvii). **Clear**, per several secondary sources; training sets such as SIDD have
  their own terms (the training-data question).
- **Restormer is Blocked.** Its repository's `LICENSE.md` is the Academic Public License: free for
  academic and non-profit use, "Commercial Use" marked as not allowed, and commercial use means contacting the authors. One
  third-party model card calls Restormer "plain MIT"; it is **wrong** about this repository, so trust the
  repository's own file. Use **NAFNet**.

*Verified from:* the swz30/Restormer LICENSE.md. NAFNet from secondary sources.

### LaMa and MI-GAN (Remove tool)

- **LaMa (big-lama)** code is Apache-2.0. The weights have no separate license file upstream; the
  maintainers have answered license questions by pointing to Apache-2.0, and the ONNX export you would use
  (Carve) is published under Apache-2.0. It was trained on Places2 (training-data question).
- **MI-GAN** code is MIT, and several sources cite a separate **`LICENSE-WEIGHTS` (MIT)** file in the
  Picsart repository for the weights. One source said the weights license was unclear; the others point to
  that file. Confirm that file in the repository yourself. Also trained on Places2.

*Verified from:* secondary sources only (several mirrors that cite the upstream files). Read the
upstream LICENSE files when you adopt either.

### Real-ESRGAN and SwinIR (super resolution)

Real-ESRGAN's code is **BSD-3-Clause** and SwinIR's is **Apache-2.0**. The caveat is the **weights**: I did
not read an explicit weights license for either, and **community-trained upscalers** (the many "ESRGAN"
models on model-sharing sites) are often CC BY-NC-SA by convention. Ship only the official weights, and
read their release notes first.

*Verified from:* secondary sources.

### CLIP (search and near-duplicates)

**Unclear.** OpenAI's `openai/CLIP` code repository is MIT, but the Hugging Face page for the weights
shows no license and has an **open discussion asking OpenAI to say which license covers the weights**,
including commercial use. It is probably intended to be MIT, but "probably" is not a clearance. Before
check whether OpenAI has answered, or evaluate a CLIP-style model whose weights state a
license explicitly (I have not verified one).

*Verified from:* the Hugging Face discussion on the model page.

## 5. How sure is each entry?

| Level | Entries |
|---|---|
| **Read the project's own license text or README this session** | LibRaw, libwebp, SQLite, ONNX Runtime, MobileSAM (the Apache-2.0 file), Depth Anything V2, SegFormer, InsightFace/SCRFD, CelebAMask-HQ, Restormer, Catch2 |
| **Secondary sources only** (model cards, package metadata, distribution copyright files, write-ups that quote the upstream file) | lensfun, libtiff, BiRefNet, U²-Net, NAFNet, LaMa, MI-GAN, Real-ESRGAN, SwinIR, BiSeNet code, YuNet, CLIP |
| **Not researched** | GLib, DirectML redistributable terms, CUDA/cuDNN redistribution terms, Visual C++ runtime redistribution, Adobe XMP Toolkit, libgphoto2, the training-data terms of every model, and the Linux system libraries (libpng, libjpeg, cairo, pango and so on, which are linked but not bundled) |

## 6. What this changes in the plan

| Plan step | Finding |
|---|---|
|(LibRaw) | Choose LGPL (shared library) or CDDL. Do not touch the GPL demosaic packs. |
|(lens correction) | lensfun as a shared library; the database as a separate CC BY-SA data folder with attribution. |
|(model licensing) | Correct, and stricter than the plan expected: see below. |
|(sky) | NVIDIA SegFormer weights are not usable. Find another model. |
|(depth) | Depth Anything V2 **Small** only. |
|(people masks) | SCRFD is blocked (use YuNet after checking). BiSeNet is unclear. |
|(denoise) | NAFNet, not Restormer. |
|(remove) | LaMa or MI-GAN, accepting the Places2 training-data question. |
|(super resolution) | Official Real-ESRGAN or SwinIR weights only. |
|(search) | Resolve the CLIP weights license first. |

**Three of the plan's named models are blocked** (SegFormer, SCRFD, Restormer) and two are unclear
(BiSeNet, CLIP). Treat the plan's model names as candidates, not decisions.

## 7. Rules for adding a dependency

1. **Read the license file in the project's own repository**, for the exact version you will use. Not the
   hub page, not a mirror's label.
2. For a model, check **code, weights and training data** separately, and check the **size or variant**
   (Depth Anything V2 changes license by size).
3. **Record it** in [THIRD_PARTY_NOTICES.md](../THIRD_PARTY_NOTICES.md) and copy the upstream license text
   into `licenses/` (or next to the model file) *in the same commit* that adds the dependency.
4. Never add a **Blocked** or **Unclear** item to a CMake download or a model manifest. Model
   manager should carry a `license` field and a source URL beside each file's hash, and refuse to list a
   model without them.
5. Prefer **dynamic linking** for LGPL libraries.
6. Check that the **installer and the Linux package** actually carry the notices (`literoom.iss` and the
   install rules in `CMakeLists.txt`). Every new bundled file needs its notice shipped with it.

## 8. Open items

- **LiteUI's license: resolved.** It is MIT (`third_party/liteui/LICENSE`). The vendored Wayland files
  each carry their own MIT-style notices, which must stay intact.
- **How Literoom will be used: resolved** by the project policy above. Blocked and Unclear items are
  treated as unusable.
- **Bundle the `ThirdPartyNotices.txt`** from the ONNX Runtime release you ship.
- Read the DirectML and CUDA/cuDNN terms before bundling either.


## Lens database (lensfun)

With `LITEROOM_LENS_DB=ON` (the default) the XML lens database from the lensfun project is downloaded and shipped in `lensdb/`. It is data only, licensed **CC BY-SA 3.0**: credit "Lens correction data from the lensfun project", ship `COPYING.CC_BY-SA_3.0` with it, and publish any changes to the database under the same license. The lensfun library (LGPL) is not built or linked.
