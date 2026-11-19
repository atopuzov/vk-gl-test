# third_party

## glad (OpenGL loader)

`glad/` is **generated** output of glad2 2.0.8 (`deps/scripts/gen_glad.sh`): OpenGL 4.1 core, extension
`GL_KHR_debug`, function aliasing enabled, built from the specs bundled with that glad2 release
(`--reproducible`, no download). Regenerating gives byte-identical files.

License: the generated files declare `SPDX-License-Identifier: (WTFPL OR CC0-1.0) AND Apache-2.0`
(the Apache-2.0 part covers `KHR/khrplatform.h` and Khronos-derived content).

There is no GL library to link: functions are resolved at runtime with `gladLoadGL(eglGetProcAddress)`
(see `app/glctx/` and `docs/ARCHITECTURE.md`).
