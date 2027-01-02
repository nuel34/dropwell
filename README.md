<img src="share/dropwell.svg" width="112" alt="Dropwell logo">

# Dropwell

Install apps on Linux by dragging them into a folder, as on a Mac.

<img src="docs/install.gif" width="640" alt="An app is dragged onto the Applications folder, and is then installed">

Many Linux apps can be downloaded as one file, an **AppImage**. On its own such a file
has no icon, isn't in your launcher, and has to be allowed to run by hand. Open it with
Dropwell and you see the app beside your Applications folder. Drag it across, and it is
installed.

- Puts the app in your launcher, with its real name and picture
- Drag an app to the trash to remove it
- Tells you when a newer version is out, and puts it in place with one click
- Keeps the old version, so you can go back to it
- Shows what is known about each app: version, size, where it came from and when
- Never asks for a password: apps go into your own home folder
- Shows where the file was downloaded from, when your browser noted it, and never runs an
  app before you open it

Apps that come as a folder in an archive, such as `.tar.xz`, `.tar.gz` or `.zip`, work too.
Packages such as `.deb` and `.rpm` belong to your
distribution's own software manager.

## 1. Install Dropwell

Download the file for your system from the
[latest release](https://github.com/nuel34/dropwell/releases/latest), and run the command in
the folder it is in:

| System | File | Command |
|---|---|---|
| Debian 13 | `dropwell_…debian13_amd64.deb` | `sudo apt install ./dropwell_*.deb` |
| Ubuntu 26.04 | `dropwell_…ubuntu26.04_amd64.deb` | `sudo apt install ./dropwell_*.deb` |
| Fedora 44 | `dropwell-….fc44.x86_64.rpm` | `sudo dnf install ./dropwell-*.rpm` |
| Arch | `dropwell-…x86_64.pkg.tar.zst` | `sudo pacman -U dropwell-*.pkg.tar.zst` |

These are for 64-bit Intel and AMD processors. The release tells how to check that a file is
genuine. For another system or processor, [build it yourself](#build-it-yourself).

Dropwell tells you at the bottom of its window when a newer version of itself is out. To
update, click **Download page** or press D, download the new file and run the same command again.

## 2. Open files with Dropwell

Right-click an AppImage or an archive such as `.tar.xz`, choose **Open With** and then
**Dropwell**. To always use it for that kind of file, make it the default there or in your
desktop's settings. You can also open Dropwell and drop files on its window.

## 3. Install an app

1. Download the AppImage of an app from its maker's website.
2. Open the file in your file manager, or drop it on the Dropwell window.
3. Drag the app onto **Applications**, or press Enter.

The app is now in your launcher. Dropwell asks whether to move the file you downloaded to
the trash, since you no longer need it.

Nobody checks AppImages for you, so only install those from a maker you trust. When you
replace an app with one from another website or another maker on GitHub, GitLab, Codeberg or
SourceForge, Dropwell warns you. It also warns when it can't tell who the maker is, as with a
link to a shared drive.

### Install several at once

Drop several files on the window together, or open them together in your file manager.
Dropwell lists the apps with their size and where they came from. Untick those you don't
want, then click **Install**. Files that hold no app stay in the list with the reason. An app
from another website than the one you have starts unticked.

<img src="docs/several.png" width="640" alt="Three apps in a list, each with a tick, its size and where it was downloaded from">

### Apps in an archive

Open the archive, or drop it on the Dropwell window; the rest is the same. In the Folio file
manager, right-click it and choose **Install with Dropwell**, since Folio unpacks archives
itself when you open them. A few things differ:

- If the archive holds several programs and doesn't say which one is the app, Dropwell lets
  you choose. It is often the one named like the app.
- After installing, Dropwell checks that your system has the libraries the app needs, and
  names those it doesn't have. Your package manager can usually install them.
- Editors made from VS Code also open their own links, so signing in works, and browsers
  made from Firefox can be chosen as the default browser. Your defaults are not changed.
- An archive with something else in it, such as documents, isn't installed. Dropwell offers
  to open it with your archive program, or to unpack it beside the file if you have none.
- An archive doesn't have to say what the app is called or how it looks, so Dropwell works
  that out. When it can't tell which file starts the app, it says so and changes nothing.
- If an app kept documents of yours beside the program, they stay with the old version when
  you replace it. Dropwell keeps that one, see "Go back to the old version".
- Archives with source code are refused, since those have to be built first.
- An app may need libraries that your system doesn't have. If it doesn't start, run it from
  a terminal to see which.

## 4. Update an app

<img src="docs/applications.png" width="640" alt="The Applications window with the installed apps, and a trash can to drag them to">

Open **Dropwell**. An app with an arrow on its picture has a newer version. Click the
arrow to see how large the download is, then click **Update**. If the app is open, close
it and open it again to use the new version.

- Dropwell looks once a day, when you open it, and reads only a little for each app and for
  Dropwell itself. Press F5 to look right away, or switch off **Look for updates** to stop it.
- Dropwell compares the new version with the one you have and downloads only what differs,
  when the maker's website allows it. How much that saves depends on the app.
- Some apps update themselves. Dropwell notices, and shows their new version.
- This works for:
  - AppImages whose maker wrote an update address into the file
  - apps you downloaded from a project's releases on GitHub with a browser that notes where
    a download came from, as Chrome and other browsers made from Chromium do
  - Visual Studio Code and editors made from it that use the same way to update

  For any other app, download the new version and open it: it replaces the one you have.
- An app you installed with an older Dropwell may have to be installed once more before
  updates from GitHub are found.
- An update comes from the place the app came from, over a secure connection, and is checked
  for damage before it replaces anything. Hardly any maker signs these apps, so Dropwell can't
  notice when somebody has broken into the maker's own account.

### Go back to the old version

When an app is replaced, Dropwell keeps the version before. If the new one doesn't work well,
select the app, press Space and click **Switch to** followed by the old version's number. The
two change places, so you can switch again. The app's settings stay as the newer version left
them, which an older one can't always read.

One old version is kept for each app, in the hidden folder `.previous` inside `Applications`.
Switch off **Keep old versions** if you need the space; the old one then goes when the app is
next updated. Apps that update themselves don't leave an old version behind.

## 5. Remove an app

Open **Dropwell** from your launcher and drag the app onto the trash, or select it and
press Delete. It goes to your desktop's trash, so you can still get it back.

The app's settings and data are kept, unless you tick **Also its settings and data**. The
folders that would go are listed below it, and they go to the trash as well. This can include
things you made in the app, so look at the list first. The box is only there when Dropwell
finds folders with the app's name, and not when your distribution's package manager has the
same app, since both would use them.

## Shortcuts

| Key | What it does |
|---|---|
| Enter | Install the app that is shown, or open the selected one |
| Space | Show what is known about the selected app |
| F5 | Look for updates now |
| D | Open the download page, when a newer Dropwell is out |
| Arrow keys | Select an app |
| Delete | Move the selected app to the trash |
| Esc | Back to Applications, or close |
| ? | Show the shortcuts |
| Q | Quit |

## Where things are

| What | Where |
|---|---|
| Your apps | `~/Applications` |
| Launcher entries | `~/.local/share/applications/dropwell-*.desktop` |
| Pictures | `~/.local/share/dropwell/icons` |
| Settings | `~/.config/dropwell/dropwell.conf` |

## If something goes wrong

- **An app does not start.** Run its file from a terminal to see why, for example
  `~/Applications/Name.AppImage`.
- **An app isn't in the launcher right away.** Some desktops only look for new apps when
  you log in again.
- **"This app was made for another kind of processor".** Look on the maker's website for
  a file for your computer: `x86_64` or `amd64` for most PCs, `aarch64` or `arm64` for
  ARM ones.

## Remove Dropwell

| System | Command |
|---|---|
| Debian, Ubuntu | `sudo apt remove dropwell` |
| Fedora | `sudo dnf remove dropwell` |
| Arch | `sudo pacman -R dropwell` |

The apps you installed with it stay in `~/Applications` and keep working.

## Build it yourself

This installs Dropwell for your user only, without a password. First install what it needs:

| Distribution | Command |
|---|---|
| Arch | `sudo pacman -S --needed base-devel cmake qt6-base qt6-declarative qt6-svg squashfs-tools tar xz unzip` |
| Fedora | `sudo dnf install gcc-c++ cmake qt6-qtbase-devel qt6-qtdeclarative-devel qt6-qtsvg squashfs-tools tar xz unzip` |
| Debian | `sudo apt install g++ cmake qt6-base-dev qt6-declarative-dev qt6-svg-plugins qml6-module-qtquick-controls qml6-module-qtquick-layouts qml6-module-qtquick-shapes qml6-module-qtquick-window qml6-module-qtquick-templates qml6-module-qtqml-workerscript squashfs-tools tar xz-utils unzip` |

In the folder you downloaded Dropwell to, run:

    ./install.sh

It is installed for your user only. AppImages now open with Dropwell, and so do `.tar.gz`,
`.tar.xz` and `.tar.bz2` archives, since many apps come in one. If you'd rather keep your
own archive program for those, choose it again as the default in your desktop's settings;
updating Dropwell won't change it back. `.zip` files keep opening as they did, since few of them hold an app for Linux; drop one on
the window, or choose **Open With** and then Dropwell. Only if no other program on your
system opens them does Dropwell do so, and it can unpack them for you.

To update, download the new code and run the same command again. To remove it:

    ./install.sh --remove

Archives open again with the program you used before. If you change from this to a package,
remove this one first, or your desktop may keep starting the old one.

## License

MIT, see [LICENSE](LICENSE).
