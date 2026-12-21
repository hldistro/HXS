# XScale 1.1

XScale keeps the RandR desktop in logical coordinates and sends each
output a buffer at its physical mode size. A scale of 2 means two physical
pixels along each axis per logical pixel. A 3840×2160 monitor at 2 next to a
2560×1440 monitor at 1.25 gives a 3968×1152 desktop. The second monitor
starts at logical x = 1920. Both monitors keep their original video modes.

## Automatic configuration

The Xorg `modesetting` driver uses this path when Glamor and TearFree are
active. XScale, RandR, Composite, Damage and Render must be enabled. No
configuration file or external compositor is required. Check the Xorg log
for `TearFree: enabled` and messages such as `Output DP-1 using XScale 5/4`.
Use `xdpyinfo -queryExtensions` to check for XScale and `xrandr --listmonitors`
to inspect logical monitor rectangles.

At startup and when a CRTC receives a new output or mode, the server
estimates horizontal and vertical DPI from the mode and physical size. It
rounds their average divided by 96 to the nearest quarter, between 1 and 4.
It reduces the factor if necessary to keep at least 800×600 logical units
when the mode allows it. Missing dimensions, either side below 40 mm,
densities above 600 DPI or disagreement above 15% give 1. Tiled outputs
default to 1. Outputs cloned on one CRTC share a scale.

To override the estimate, use the output name as the Monitor identifier
in an Xorg configuration fragment such as `xorg.conf.d/30-scale.conf`.

```conf
Section "Monitor"
    Identifier "DP-1"
    Option "Scale" "2"
EndSection

Section "Monitor"
    Identifier "HDMI-1"
    Option "Scale" "5/4"
    Option "RightOf" "DP-1"
EndSection
```

Use `auto` to estimate the scale or `1` to keep an output at 1×.
Fixed scales accept a decimal with up to four fractional digits or a
positive numerator and denominator, each fitting in 16 bits. The supported
ratio is 1/4 through 8. The logical layout must fit the screen size limits.
The startup option `-extension XScale` disables XScale for the whole server.

Rotation, reflection and custom RandR transforms (including
`xrandr --scale`) use the existing transform path at 1×. An explicit
`SetCrtcScale` request pins the scale to the CRTC, including across mode
changes and reconnects, for the life of that CRTC. Set it to 1 before
applying a transform. The setting in the Monitor section follows the output.

## Window and compositor clients

The [protocol header](../src/Xext/xscale/xscaleproto.h) defines the wire
structures. [The XCB test client](../test/xscale-client.c) shows how to
send requests and handle replies.

* Legacy clients draw at 1×. The compositor scales their pixels at output
  time. Text and images drawn at 1× cannot gain native detail this way.
* A client that can redraw at different resolutions selects
  `XScaleNotifyMask` on its top-level window and calls `SetWindowMode` with
  `XSCALE_MODE_AWARE` and both fixed fields zero. Use the reply and subsequent
  `XScaleNotify` events to resize buffers and redraw. Window managers see
  logical geometry. The owner draws in backing pixels, including in
  subwindows. A window straddling two outputs has one backing. While its
  current output is still covered, switching requires the new output to
  contain the center and cover over 25% more area than the current output.
* For a client drawing at a fixed density use `SetClientScale`. A zero
  target selects the calling connection. A window ID selects its owner.
  Match the factor to the toolkit's rendering scale. Setting an environment
  variable alone does not send this request. Setting 1 restores legacy
  geometry. The initial X11 connection setup predates this request, so
  query the root geometry again after changing it.
* A traditional compositor manually redirecting a window temporarily gets
  a 1× backing for that window. Releasing the redirect restores its policy.
* An XScale compositor can use `GetCrtcScale`, `GetWindowInfo` and
  `RegisterCompositor` on the root. Registration is exclusive per screen.
  `PresentCrtcPixmap` requires a compatible native-size pixmap. The
  modesetting path supports submission for the next vblank and accepts an
  already signalled acquire fence. A busy
  CRTC, unsignalled fence or later target requires retrying. A successful
  submission acknowledges queuing. It does not signal completion.
  Deregistration or disconnect returns control to the built-in path.
* On a local connection, request version 1.1 with `QueryVersion` before
  using `XSCALE_PRESENT_FLAG_OUT_FENCE`. With XCB, pass
  `XCB_REQUEST_REPLY_FDS` and check `nfd` and `hasReleaseFence` in the reply.
  On atomic KMS with `OUT_FENCE_PTR`, the returned sync file signals when
  the **previous** framebuffer on that CRTC has been released. Keep the
  newly submitted buffer intact until a later flip releases it. Close the
  descriptor after use. A reply with `nfd = 0` supplies no completion
  guarantee. Version 1.0 requests keep their original reply layout and
  never receive an unsolicited descriptor.

## Verification

With the usual Xorg build dependencies and XCB development libraries
available, run the following from the repository root.

```sh
meson setup build -Dxorg=true -Dxvfb=true -Dglamor=true -Dxscale=true
meson compile -C build
meson test -C build unit
meson test -C build --suite xscale --print-errorlogs
```

The protocol tests require XCB and xcb-randr 1.12 or later. Installing
the XCB bindings for Composite, Present, SHM, Shape and XInput enables
additional coverage. On linkers supporting `--wrap`, private Xvfb sessions
exercise the actual composition and Present code through connected sockets.
The KMS test supplies simulated DRM events. Physical page flips, cursor
planes, display reconnects and VT switching still require a hardware test.
