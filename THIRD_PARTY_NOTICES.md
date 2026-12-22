# Third-party notices

Literoom's own code is under the MIT license ([LICENSE](LICENSE)). This page lists the third-party
components that are shipped with Literoom, compiled into it, or needed to build it, and where each
license text is. The full audit, including components planned is in
[docs/licenses.md](docs/licenses.md).

## Shipped with Literoom

| Component | Where it is used | License | License text |
|---|---|---|---|
| **MobileSAM** (ONNX encoder and decoder) | Object selection. The files are in `models/`, copied next to the program by CMake and by the Windows installer, and installed under `share/literoom/models` in the Linux package. | Apache-2.0 | `models/LICENSE.txt` (travels with the models) |
| **ONNX Runtime** | Runs the models. Only in builds made with `LITEROOM_ONNX=ON`: `onnxruntime.dll` on Windows, `libonnxruntime.so*` on Linux. | MIT | `licenses/onnxruntime-LICENSE.txt`. Also ship the `ThirdPartyNotices.txt` from the ONNX Runtime release you bundle. |
| **libtiff** | TIFF open and export. Linked into the program in every build (downloaded and built static on Windows). | libtiff (HylaFAX-style, permissive; keep the notice) | `licenses/libtiff-LICENSE.txt` |
| **zlib** | Deflate for libtiff. Linked into the program in every build. | zlib license (permissive) | `licenses/zlib-LICENSE.txt` |
| **libwebp** (with libwebpmux) | WebP open and export. Linked into the program in every build. | BSD-3-Clause, with Google's WebM patent grant (the `PATENTS` file of libwebp: ship it too when you bundle the library) | `licenses/libwebp-LICENSE.txt` |
| **LiteUI** | The UI library, compiled into the program (`third_party/liteui`). | MIT, the same author and license as Literoom. | `third_party/liteui/LICENSE` |
| **Wayland protocol bindings** (Linux) | Generated glue in `third_party/liteui/wayland-protocols`, compiled into the program. | MIT-style. Each file carries its own copyright and permission notice. | In each file's header. Keep those headers intact. |

## Needed to build or test, not shipped

| Component | Use | License |
|---|---|---|
| **LibRaw** 0.22.3 | RAW decoding, only with `LITEROOM_RAW=ON`; built as a shared library and linked by the tests only so far. Move it to "Shipped" when the app links it. | LGPL-2.1 or CDDL-1.0 (`licenses/libraw-LICENSE.LGPL.txt`, `licenses/libraw-LICENSE.CDDL.txt`) |
| **Catch2** | Unit tests. Fetched by CMake when you configure. | Boost Software License 1.0. It lets you distribute compiled programs without the notice, and nothing from it is in a release. |

## Used from the system, not bundled

On Linux the program links the system's libwayland, cairo, pango, EGL/GLES, xkbcommon, libpng and
libjpeg. (libtiff, zlib and libwebp are built into the program, not taken from the system.) They are not copied into the package: the `.deb` lists them as dependencies. They are
licensed by their own projects. On Windows the program uses the operating system's image codecs
(WIC) and, when ONNX is enabled, the Visual C++ runtime DLLs that the installer copies from the
build folder (Microsoft's redistribution terms apply to those).
