Install apps on Linux by dragging them into a folder, as on a Mac.

Dropwell opens AppImages and apps in archives (`.tar.xz`, `.tar.gz`,
`.zip` and others), puts them in your launcher, updates them, and removes them again, all without a
password. The [manual](https://github.com/nuel34/dropwell#readme) tells how it works.

## New in this version

This is a security update, so please install it.

- **Another maker under the same website:** anyone can put files on GitHub, GitLab, Codeberg or
  SourceForge. Dropwell now tells the makers there apart, and warns you before an app from one of them
  replaces an app from another. Before, it only compared the website.
- **Harmful archives:** a small file could fill the memory or the disk as soon as it was opened.
  Dropwell now stops when looking into a file takes far too much.

To update, install the new file as below. Your apps stay as they are.

## Install

| System | File | Install |
|---|---|---|
| Debian 13 | `…debian13_amd64.deb` | `sudo apt install ./<file>` |
| Ubuntu 26.04 | `…ubuntu26.04_amd64.deb` | `sudo apt install ./<file>` |
| Fedora 44 | `….fc44.x86_64.rpm` | `sudo dnf install ./<file>` |
| Arch | `…x86_64.pkg.tar.zst` | `sudo pacman -U <file>` |

64-bit Intel and AMD only.

## Checking a download

The packages are signed with the key in `dropwell-signing-key.asc`. Its fingerprint is
`F9D3 19BC 474C BB71 49A3 7B08 AA54 E8D5 AD14 E2E9`.

- **Fedora:** `sudo rpm --import dropwell-signing-key.asc`, then `rpm -K <file>`
- **Arch:** `sudo pacman-key --add dropwell-signing-key.asc`, then
  `sudo pacman-key --lsign-key F9D319BC474CBB7149A37B08AA54E8D5AD14E2E9`. Keep the `.sig` file next to
  the package, and check it with `pacman-key --verify <file>.sig`. Without these steps,
  download the package alone: pacman refuses it when a `.sig` file it can't check is beside it.
- **Debian, Ubuntu:** `gpg --import dropwell-signing-key.asc`, then
  `gpg --verify SHA256SUMS.asc SHA256SUMS` and `sha256sum --ignore-missing -c SHA256SUMS`
