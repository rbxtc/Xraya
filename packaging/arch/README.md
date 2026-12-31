# Arch Linux PKGBUILD

This directory builds a single package containing both binaries:

- `/usr/bin/xraya`
- `/usr/libexec/xraya-capture-helper`

The package also installs the systemd socket/service units, Polkit action and
rule, tmpfiles entry, desktop entry, and application icon. The project license
and the bundled icon and font notices are installed in `/usr/share/licenses/xraya/`.

## Build and install

Run from the repository root:

```bash
cd packaging/arch
makepkg -si
```

`prepare()` copies `src/`, `helper/`, `resources/`, `CMakeLists.txt`, and
`LICENSE` into `$srcdir`, so local uncommitted changes are included.
`makepkg` must run as a normal user; `makepkg -si` uses `sudo` for pacman.

The package depends on `qt6-base`, `qt6-svg`, and `xray`. `nftables` and
`iptables` are optional runtime dependencies for transparent TPROXY/REDIRECT
capture; TUN mode needs the `tun` kernel module and `/dev/net/tun`.

The post-install script creates `/run/xraya` and enables
`xraya-captured.socket`. The helper binary is installed at
`/usr/libexec/xraya-capture-helper`, matching the GUI's helper discovery path.
