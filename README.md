# HXS — Humanized X Server

HXS is a fork of [XLibre](https://github.com/X11Libre/xserver) developed for HLD and the XDE desktop environment. It is an X server that implements the X11 protocol.

The project aims to remove support that HLD and XDE do not need, add per-monitor scaling, and address issues with monitors running at different refresh rates.

## Status

HXS is under development. Its XScale extension provides per-monitor scaling, including fractional scales. The implementation has automated tests, but still needs testing with physical monitors. See [XScale](doc/XScale.md) for configuration, client support, and current limitations.

Support for monitors with different refresh rates is a project goal and should not be considered a completed feature.

## Building

HXS uses [Meson](https://mesonbuild.com/) and Ninja. Install the X server build dependencies, then run:

```sh
meson setup build -Dxorg=true -Dxvfb=true -Dglamor=true -Dxscale=true
meson compile -C build
```

Build options are listed in [meson_options.txt](meson_options.txt). The [XLibre build guide](https://github.com/X11Libre/xserver/wiki/Building-XLibre) is also useful for dependencies and drivers, though it describes the upstream project.

To choose an installation prefix, pass it when setting up the build directory, for example `--prefix=/usr/local`. Install the build with:

```sh
meson install -C build
```

## Testing

Run the unit and XScale tests with:

```sh
meson test -C build unit --print-errorlogs
meson test -C build --suite xscale --print-errorlogs
```

Some XScale tests require XCB development libraries. The automated tests use virtual displays and simulated KMS events; they do not replace testing on physical hardware. See the [verification instructions](doc/XScale.md#verification) for details.

## Documentation

- [Source tree](doc/source-tree.md) and [architecture overview](doc/CODE_OVERVIEW.md)
- [XScale](doc/XScale.md)
- [XLibre fork history](doc/HISTORY.md)

## Configuration

HXS retains Xorg configuration mechanisms. The [Xorg configuration guide](https://wiki.archlinux.org/title/Xorg#Configuration) is a useful general reference. For per-monitor scale settings and driver requirements, see [XScale configuration](doc/XScale.md#automatic-configuration).

## Contributing

Issues and changes specific to HXS can be submitted to the [HXS repository](https://github.com/hldistro/HXS). See [CONTRIBUTING.md](CONTRIBUTING.md) for contribution guidelines. For issues specific to upstream XLibre, consult the [XLibre repository](https://github.com/X11Libre/xserver).

## License and credits

HXS is based on XLibre and the projects it derives from. Copyright and license notices are retained in the source; see [COPYING](COPYING) for license information.
