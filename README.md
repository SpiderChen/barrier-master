# Barrier

Eliminate the barrier between your machines.
Find [releases for windows and macOS here](https://github.com/debauchee/barrier/releases).
Your distro probably already has barrier packaged for it, see [distro specific packages](#distro-specific-packages)
below for a list. Alternatively, we also provide a [flatpak](https://github.com/flathub/com.github.debauchee.barrier)
and a [snap](https://snapcraft.io/barrier).

### Contact info:

- `#barrier` on LiberaChat IRC network

#### CI Build Status

Master branch overall build status: [![Build Status](https://dev.azure.com/debauchee/Barrier/_apis/build/status/debauchee.barrier?branchName=master)](https://dev.azure.com/debauchee/Barrier/_build/latest?definitionId=1&branchName=master)

|Platform       |Build Status|
|            --:|:--         |
|Linux          |[![Build Status](https://dev.azure.com/debauchee/Barrier/_apis/build/status/debauchee.barrier?branchName=master&jobName=Linux%20Build)](https://dev.azure.com/debauchee/Barrier/_build/latest?definitionId=1&branchName=master)|
|Mac            |[![Build Status](https://dev.azure.com/debauchee/Barrier/_apis/build/status/debauchee.barrier?branchName=master&jobName=Mac%20Build)](https://dev.azure.com/debauchee/Barrier/_build/latest?definitionId=1&branchName=master)|
|Windows Debug  |[![Build Status](https://dev.azure.com/debauchee/Barrier/_apis/build/status/debauchee.barrier?branchName=master&jobName=Windows%20Build&configuration=Windows%20Build%20Debug)](https://dev.azure.com/debauchee/Barrier/_build/latest?definitionId=1&branchName=master)|
|Windows Release|[![Build Status](https://dev.azure.com/debauchee/Barrier/_apis/build/status/debauchee.barrier?branchName=master&jobName=Windows%20Build&configuration=Windows%20Build%20Release%20with%20Release%20Installer)](https://dev.azure.com/debauchee/Barrier/_build/latest?definitionId=1&branchName=master)|
|Snap           |[![Snap Status](https://build.snapcraft.io/badge/debauchee/barrier.svg)](https://build.snapcraft.io/user/debauchee/barrier)|

Our CI Builds are provided by Microsoft Azure Pipelines, Flathub, and Canonical.

### What is it?

Barrier is software that mimics the functionality of a KVM switch, which historically would allow you to use a single keyboard and mouse to control multiple computers by physically turning a dial on the box to switch the machine you're controlling at any given moment. Barrier does this in software, allowing you to tell it which machine to control by moving your mouse to the edge of the screen, or by using a keypress to switch focus to a different system.

Barrier was forked from Symless's Synergy 1.9 codebase. Synergy was a commercialized reimplementation of the original CosmoSynergy written by Chris Schoeneman.

At the moment, barrier is not compatible with synergy. Barrier needs to be installed on all machines that will share keyboard and mouse.

### What's different?

Whereas Synergy has moved beyond its goals from the 1.x era, Barrier aims to maintain that simplicity.
Barrier will let you use your keyboard and mouse from one computer to control one or more other computers.
Clipboard sharing is supported.
That's it.

### Project goals

Hassle-free reliability. We are users, too. Barrier was created so that we could solve the issues we had with synergy and then share these fixes with other users.

Compatibility. We use more than one operating system and you probably do, too. Windows, OSX, Linux, FreeBSD... Barrier should "just work". We will also have our eye on Wayland when the time comes.

Communication. Everything we do is in the open. Our issue tracker will let you see if others are having the same problem you're having and will allow you to add additional information. You will also be able to see when progress is made and how the issue gets resolved.

### Usage

Install and run barrier on each machine that will be sharing.
On the machine with the keyboard and mouse, make it the server.

Click the "Configure server" button and drag a new screen onto the grid for each client machine.
Ensure the "screen name" matches exactly (case-sensitive) for each configured screen -- the clients' barrier windows will tell you their screen names (just above the server IP).

On the client(s), put in the server machine's IP address (or use Bonjour/auto configuration when prompted) and "start" them.
You should see `Barrier is running` on both server and clients.
You should now be able to move the mouse between all the screens as if they were the same machine.

Note that if the keyboard's Scroll Lock is active then this will prevent the mouse from switching screens.


### Use a Mac window as a Windows extended display

Install the [standalone Parsec Virtual Display Driver for Windows](https://builds.parsec.app/vdd/parsec-vdd-0.45.0.0.exe) on the Windows host. Both computers need a Barrier build with protocol 1.8. In the Windows Barrier settings, select **Allow trusted clients to open a Windows extended display** and apply the change. This enables TLS and client certificate verification. Connect the Mac as a configured Barrier client and confirm the fingerprints on first pairing.

On the Mac, click **Open Windows extended display**. Drag a Windows application onto the new monitor, then click or type inside the Mac window. Each press opens a separate window and leases a separate Windows monitor, up to four. Use the green full-screen button on each viewer and swipe between its macOS Spaces. Closing the main settings window keeps viewers at their current size and position. Closing a viewer removes only its monitor. Quitting Barrier or disconnecting releases all its monitors. The default **Input → Windows system pointer** supports the desktop, terminal, browsers and foreground applications. The main-window checkbox applies immediately to every open viewer and sets the default for new viewers. Use an individual viewer’s Input menu to override its mode. With **Independent app input** enabled, click inside an application on the virtual monitor to select the recipient of Mac clicks, scrolling and text. Windows keeps its physical pointer for the host user. Applications choose how to handle background window messages. Games using raw input, system shortcuts and window chrome may require shared control. Choose **Input → Windows system pointer** if a program ignores background clicks or text. If Windows has saved a cloned layout, select **Extend** for the virtual monitor in Windows Display settings.

Windows keyboard and mouse sharing continues across the configured edges of the physical desktop while the viewer is open. While Barrier routes the Windows keyboard and mouse to the Mac, clicking inside a viewer uses the Windows system pointer and sends typing to the focused application on that display. Hover over the viewer’s desktop image to scroll, even while another Mac window has focus. When the Windows pointer returns to the host, each viewer resumes its selected input mode. Hold the left mouse button to drag a Windows window across the edge onto the virtual monitor.

With a viewer active, use the macOS **Resolution** menu to choose a fixed pixel size or **Automatic (match window)**. Fixed mode keeps its requested resolution when you resize the viewer or switch Spaces. The **Mac display modes** submenu offers common MacBook sizes, including 1440 × 900, 1512 × 982, and 1728 × 1117. It also lists eligible logical desktop sizes reported by the Mac display containing the viewer. The menu shows the size of the streamed desktop canvas. In automatic mode, the Mac requests the pixel size of its window, including Retina scaling, after resizing, entering full screen, or moving between displays. Windows selects the closest supported virtual monitor mode and fits the preview to the window. Automatic and fixed resolutions are capped at 2560 × 1440 (1440 × 2560 in portrait). Larger Retina windows keep their aspect ratio within this limit. A client without adaptive-size support keeps the original 1280 × 720 preview limit. Updated peers stream moving pictures using low-delay H.264 with a 60 Hz capture target. Choose **Video** in the active viewer to select the bandwidth profile. The Windows encoder shares the highest selected budget across open video sessions, sends pictures in fragments of up to 6 KiB, and defers them while audio or input is waiting. During H.264 playback, localized changes such as a blinking caret are sent as native-resolution patches and preserve refinement progress. Broad motion such as scrolling switches back to video. The viewer keeps the last complete picture visible while receiving the native-resolution detail strips, then presents the sharper picture in one update. Peers without matching video support use JPEG. The Mac starts with 160 ms of audio and increases the prebuffer after an underrun, up to 280 ms. An unchanged image needs only poll and status messages. Audio uses the existing audio settings. Between two protocol 1.8 peers, 20 ms audio blocks use approximately 66, 258 or 386 kbit/s of encoded payload (low, medium or high). Silent blocks use one byte each. Transport overhead is additional. Older clients continue to receive PCM.

### Contact & support

Please be aware that the *only* way to draw our attention to a bug is to create a new issue in [the issue tracker](https://github.com/debauchee/barrier/issues). Write a clear, concise, detailed report and you will get a clear, concise, detailed response. Priority is always given to issues that affect a wider range of users.

For short and simple questions or to just say hello find us on the LiberaChat IRC network in the #barrier channel.

### Contributions

At this time we are looking for developers to help fix the issues found in the issue tracker.
Submit pull requests once you've polished up your patch and we'll review and possibly merge it.

Most pull requests will need to include a release note.
See docs/newsfragments/README.md for documentation of how to do that.

## Distro specific packages

While not a comprehensive list, repology provides a decent list of distro
specific packages.

[![Packaging status](https://repology.org/badge/vertical-allrepos/barrier.svg)](https://repology.org/project/barrier/versions)

## FAQ - Frequently Asked Questions

**Q: Does drag and drop work on linux?**

> A: No *(see [#855](https://github.com/debauchee/barrier/issues/855) if you'd like to change that)*


**Q: What OSes are supported?**

> A: The [most recent release](https://github.com/debauchee/barrier/releases/latest) of Barrier is known to work on:
>  - Windows 7, 8, 8.1, 10, and 11
>  - macOS *(previously known as OS X or Mac OS X)*  
>    - _The current GUI does **not** work on OS versions prior to macOS 10.12 Sierra (but see the related answer below)_
>  - Linux
>  - FreeBSD
>  - OpenBSD


**Q: Are 32-bit versions of Windows supported?**

> A: No


__Q: Is it possible to use Barrier on Mac OS X / OS X versions prior to 10.12?__

> A: Not officially.
>   - For OS X 10.10 Yosemite and later:
>     - [Barrier v2.1.0](https://github.com/debauchee/barrier/releases/tag/v2.1.0) or earlier _may_ work.
>   - For Mac OS X 10.9 Mavericks _(and perhaps earlier)_:
>     1. the command-line portions of the [current release](https://github.com/debauchee/barrier/releases/latest) _should_ run fine.
>     2. The GUI will _not_ run, as that OS version does not include Apple's *Metal* framework.
>         - _(For a GUI workaround for Mac OS X 10.9, see the [discussion at issue #544](https://github.com/debauchee/barrier/issues/544))_

> Note: Only versions [v2.3.4](https://github.com/debauchee/barrier/releases/tag/v2.3.4) and [later](https://github.com/debauchee/barrier/releases/latest) of Barrier can be supported by this project.
>  - Anyone using an earlier version is advised to upgrade due to recently-addressed security vulnerabilities *(and other bug fixes)*. 
>    - This is especially important for computers accessible from the public Internet *(or from other shared/untrusted networks, such as when using shared WiFi)*.


**Q: How do I load my configuration on startup?**

> A: Start the binary with the argument `--config <path_to_saved_configuration>`


**Q: After loading my configuration on the client the field 'Server IP' is still empty!**

> A: Edit your configuration to include the server's ip address manually with
> 
>```
>(...)
>
>section: options
>    serverhostname=<AAA.BBB.CCC.DDD>
>```

**Q: Are there any other significant limitations with the current version of Barrier?**

> A: Currently:
>    - Barrier currently has limited UTF-8 support; issues have been reported with processing various languages.
>      - *(see [#860](https://github.com/debauchee/barrier/issues/860))*
>    - There is interest in future support for the Wayland compositor/display server protocol *([official site](https://wayland.freedesktop.org/) | [Wikipedia article](https://en.wikipedia.org/wiki/Wayland_(display_server_protocol)))* on Linux.
>      - As of late 2021, there is no expected completion date for *Wayland* support.
>      - *(see [#109](https://github.com/debauchee/barrier/issues/109) and [#1251](https://github.com/debauchee/barrier/issues/1251) for status or to volunteer your talents)*
>
> The complete list of open issues can be found in the ['Issues' tab on GitHub](https://github.com/debauchee/barrier/issues?q=is%3Aissue+is%3Aopen). Help is always appreciated.
