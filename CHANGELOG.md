# Changelog

When reporting a problem, **Help › Save a report for support** collects the version and everything else that helps.

## 0.1.1

Everybody with 0.1.0 should take this version: it removes a fault that could damage the disk of macOS.

- **Writes that Hyper-V refuses are repeated.** The disk driver told macOS that they had worked. It took a machine with far too much memory for the computer to bring this about, and then macOS did not start any more.
- **Every choice of memory and processors starts.** Half of the computer's memory or more, for example 16 of 32 GB, left Windows without a graphics card for macOS. A size that does not fit at the moment is now made smaller for that start, and the log says so.
- **A large macOS no longer harms other programs.** With a little less than half of the memory, for example 14 of 32 GB, console programs of Windows could end with the message "Insufficient quota".
- **Starts that took half a minute or did not get anywhere.** Hyper-V sometimes refuses a device of the machine its connection and tells nobody. WSmacOS now notices and starts the machine once more, which takes a few seconds.
- **A network service of Windows that hangs** no longer keeps macOS from starting. WSmacOS ends that service, and Windows starts it again.
- **The microphone of Windows** in macOS. It is opened only while a program of macOS records. **Machine › Devices for macOS** turns it off.
- **Windows may sleep while macOS runs.** macOS stands still meanwhile, and its clock is right again afterwards.
- **Your folder in macOS as a drive** works at once after the installation. Before, Windows said that the password was wrong until macOS had made keys for the account. WSmacOS also waits longer for a macOS that is busy with its login: it gave up after half a minute, and with one or two processors the drive then never came.
- **The removal of WSmacOS** takes its two empty registry keys for `.dmg` and `.pkg` files along.

## 0.1.0

The first version, for testing. I have run it on two computers so far: Windows 11 Pro on an Intel Core Ultra 7 258V with Arc 140V, and Windows 11 Home on a Core i7-9750H with GeForce GTX 1650. AMD processors have started macOS in an emulator only.

- **macOS Tahoe 26 installs itself** on plain Hyper-V: WSmacOS loads it from Apple's servers, checks it, and needs nobody at the keyboard. That took 20 to 27 minutes on my two laptops, without the download.
- **Faults of graphics drivers** that I found on the way are worked around: wrong colours and films without brightness on a GeForce GTX 1650, crashes of the drivers of NVIDIA and of Intel UHD graphics.
- **Metal on your graphics card**, films decoded by it, sound, folders and clipboard shared with Windows.
- **Your folder in macOS as a drive in Windows**, when it is turned on in the menu.
- **Cameras, smart card and NFC readers, USB devices** of Windows in macOS, on a USB 3 controller of its own that macOS drives without any extra driver.
- **Bluetooth** of Windows in macOS, when it is turned on in the menu: find devices, pair, and talk with them. Changes at the next start of macOS.
- **Closing the window** turns macOS off, or lets it run on, as you choose. The blue button brings the window back.
- **Memory and processors** choose themselves, about half of what the computer has, unless you do. When Windows has less memory left, macOS gets less for that start.
- **21 languages**: Arabic, simplified and traditional Chinese, Czech, Dutch, English, French, German, Hindi, Indonesian, Italian, Japanese, Korean, Persian, Polish, Portuguese, Russian, Spanish, Turkish, Ukrainian and Vietnamese. Setup speaks all of them but Hindi. Tell me about a word that sounds wrong in yours.
- **A small live picture** of macOS in the window, always during the installation.
- **macOS moves** to another folder or drive, and its disk grows, from the menu. The file of the disk gives the space of deleted files back in steps of 1 MB, so it stays 2 to 3 GB smaller.
- **WSmacOS looks for newer versions of itself** once a day and installs them when you press the button. It checks who signed them.
- **Your keyboard layout, language and time zone** come from Windows when macOS is installed.
- **Applications of macOS** in the window and in the menu of the icon: open, install by double click or drop, shortcuts on the desktop of Windows.
- **`WSmacOS.exe shell`** runs commands of macOS in the terminal of Windows.
- **A boot loader of its own**, WSBoot, a freestanding UEFI program of 16,896 bytes. Normal starts, Recovery, the installer and updates all go through it.
- **A fault of macOS itself**, in its driver for the clock, is worked around. It reads a few bytes too far on a computer whose clock is built like that of Hyper-V, and once in my 128 starts that stopped the kernel.
- **After a crash of WSmacOS** the next start ends the macOS that was left behind, and goes on.
- **Logs made for computers I do not have**: one file for each run, and one click puts them into a report. When the kernel of macOS stops, its complete reason is in the log, and macOS starts again after 2 seconds. Nothing is sent by itself.
