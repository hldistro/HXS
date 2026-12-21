# Source tree

The server implementation lives under `src/`, grouped by subsystem:

```text
src/
  config/          device and server configuration
  dix/             device-independent server core
    input/         input devices, events and gestures
    resources/     core resources, selections, properties and graphics objects
  mi/              machine-independent rendering and screen operations
    drawing/       generic drawing primitives
  fb/              software framebuffer
    drawing/       framebuffer drawing primitives
  os/              operating-system integration
    auth/          access control and authentication
    compat/        libc compatibility implementations
  Xext/            protocol extensions
    glx/indirect/  indirect GLX protocol handling
    xinput/        XInput protocol handlers
      xi1/         XInput 1 handlers
      xi2/         XInput 2 handlers
    xkeyboard/     XKB and device-dependent keyboard support
  miext/           machine-independent extensions and helpers
  glamor/          OpenGL acceleration
  exa/             EXA acceleration
  hw/              server implementations, drivers and hardware support
  include/         shared and public headers
  msutil/          shared utility code
```

The root `meson.build` configures the build and includes each subsystem's
`meson.build`. Tests, documentation and ABI tools remain in `test/`, `doc/`
and `abi/`, respectively. Build artifacts belong under `build/`.
