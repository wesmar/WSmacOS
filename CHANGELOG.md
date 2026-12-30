# Changelog

When reporting a problem, **Help › Save a report for support** collects the version and everything else that helps.

## 0.2.3

- **Files dragged out of macOS.** Take files or folders in Finder and let them go on the desktop of Windows, in Explorer or in any
  program that takes files. They are copied, and macOS keeps its own. It needs no drive letter: with **Files of macOS in
  Windows** turned on Windows reads them from that drive, without it WSmacOS brings them over. Go back into macOS with them, and
  nothing has happened.
- **Full screen with Alt+Enter.** For the desktop of macOS, also in the menu **View** and in that of the icon in the notification
  area, and for the window of a single Mac program. The same keys lead back.
- **The numbers of your own Mac, when you have one.** macOS gets a serial number that belongs to no other Mac, and iMessage and FaceTime
  may not be activated with it. The window of the installation now has **My own Mac…**, where you can give macOS the numbers of a Mac
  that is yours, and `WSmacOS.exe identity` shows and changes them later. Nobody needs to fill in anything, and Apple decides
  what it accepts. The report for support leaves these numbers out.
- **A minimised program comes back when it is opened again.** From the Start menu or its shortcut, as from the Dock.
- **A hint about a slow network.** The panel **This PC** says when the network adapter of Hyper-V takes no large sends, because macOS
  then sends to Windows several times slower.

## 0.2.2

- **Files through the clipboard.** Copy files or folders in Explorer and paste them in Finder, or the other way round. Files of
  Windows are read where they are, so nothing is copied twice, and macOS sees only the ones that were copied. With
  **Files of macOS in Windows** turned on, Explorer copies large ones from that drive itself, with its own progress and Cancel.
- **Files dragged from Explorer into macOS.** Onto the window of a single Mac program, or onto the whole desktop with its folders and
  its Dock. They arrive where you let them go: in a letter as an attachment, on a page that takes files, in a folder of Finder.
  A program that takes nothing at that place opens them, if it can show them.
- **macOS starts with Windows, when you want it.** The menu has **Start macOS with Windows, in the background**. macOS then starts
  as you log in, with nothing but its icon in the notification area, and its programs open without the wait for its start.
- **A locked macOS asks for its password.** After a while without use macOS locks itself, and a program opened from Windows then had no
  window. Now the picture of macOS comes with the question for the password, and goes again when only the program is wanted. While
  windows of Mac programs are on your desktop, macOS does not lock itself: the lock of Windows is there for that.
- **Notifications of long sessions.** WSmacOS no longer keeps those that were closed or opened in Windows.
- **The report for support knows more about the network.** It says when an adapter takes no large sends. On that of Hyper-V this makes
  macOS send to Windows several times slower; on my laptop it had been turned off, and with it back on a copy from macOS runs
  at 960 MB/s where it was 240.

## 0.2.1

- **Films over the whole monitor, also from the window of a single program.** The full screen of a page, as on YouTube, covers the
  monitor, sharp and pixel for pixel, and Esc brings the window back to its place. On my Arc 140V each way takes a little more
  than a second. The screen stays on while a film plays.
- **macOS and the graphics card share the memory better.** A graphics card without memory of its own keeps its pictures in that of
  Windows. A 4K film beside a macOS with 12 of 32 GB could leave too little for both, and the picture stood still. WSmacOS now
  keeps 8 GB free for that, and Windows gives macOS its memory page by page where it has to.
- **A lost graphics card no longer means a lost macOS.** A driver that starts anew takes the card away from every program. WSmacOS
  says so, now also when only windows of single programs are there, and **Restart macOS** turns macOS off in order and brings it
  back with the program that was in front. On my laptop that takes about a minute. A fault inside the driver no longer ends
  WSmacOS either: only the thread it happened on stops.
- **Turning off comes to an end.** A program with a question open, as Chrome after its first start, keeps macOS on, as on any Mac.
  WSmacOS now names it after a minute and offers **Turn off anyway**.
- **A program of macOS that does not answer can be ended.** When its window does not close, WSmacOS asks after about seven seconds,
  as Windows does for its own programs.
- **Smaller things about the windows.** A window that is maximised, restored and maximised again stays maximised, also when it
  comes from Chrome, which is taller than any screen in its first moment. A new window lies on the monitor as a whole. Short
  messages of a program, such as "Hold ⌘Q to Quit", lie over its window and not in a window of their own.
- **Shortcuts and commands reach macOS every time.** A shortcut or `WSmacOS.exe shell` that came and went within a moment could
  leave the door for the next ones closed until macOS was started again.

## 0.2.0

- **Programs of macOS in windows of their own on the desktop of Windows.** Open Safari, Notes or Terminal from the Start menu, the
  taskbar or the panel **Apps**, and only that program comes, beside your Windows programs, with its own icon in the taskbar.
  The desktop of macOS stays hidden and is there when you want it. A window can be moved, resized, minimised and maximised, its round
  corners and its shadow are those of macOS, pixel by pixel, and its menus open where they belong. The menu bar of the program lies
  above its window. Palettes, such as fonts and colours, lie over the document they belong to, and so do the questions of a program.
  The left Alt key alone goes to the menus with the keyboard, as in programs of Windows, and Ctrl is Command there: Ctrl+C
  copies, Ctrl+W closes a window, Ctrl+Q ends the program. When macOS is off, it is started
  first: on my Arc 140V the window was there after about half a minute, and after one to three seconds when macOS ran already.
  The full screen of a page, as for a film on YouTube, is not there yet in such a window. The desktop of macOS has it.
- **The applications of macOS are in the Start menu**, in the folder **macOS**, and can be pinned to the taskbar. The menu **File**
  turns that off.
- **Notifications of macOS arrive in Windows**, with the name and the icon of the program that sent them. A click opens it. The menu
  **Devices for macOS** or `--no-notifications` turns them off.
- **Explorer shows what is in files for macOS.** A `.dmg` or `.pkg` has the icon of the application inside, a document of Pages,
  Numbers or Keynote its first page, and an `.icns` file itself. Files of another program that shows them already are left to it.
- **Icons in every size.** Shortcuts and the taskbar have the icons of macOS sharp up to 256 pixels, and as large as those of other
  programs beside them.
- **More kinds of disk images are read**: LZFSE, bzip2, ADC and xz besides zlib, on HFS+ and APFS.
- **A hidden macOS works less.** While its desktop is not on the screen, it is drawn 15 times a second instead of 60 or 120, and at
  full speed again the moment it is shown.
- **Removing WSmacOS takes its shortcuts along**, those of the applications of macOS on the desktop, in the Start menu and in the
  taskbar, also when macOS itself stays on the drive.
- **Long commands** of `WSmacOS.exe shell` no longer go through the terminal of macOS, which could stop answering at lines of more
  than about a thousand characters.

## 0.1.4

- **Films in Chrome and Firefox are decoded by the graphics card.** Up to 0.1.3 only Safari got the card for VP9, the format of
  YouTube. Now every browser built on Chromium and Firefox get it too, with their sandboxes on. Chrome plays VP9 and AV1 in 4K at
  60 pictures a second on my Arc 140V without losing one. Firefox plays VP9 in 1080p at 60 just as evenly on my GTX 1650, and in
  4K at 60 it shows about 45 of them.
- **AV1.** YouTube and others send it more and more. Where the graphics card decodes AV1, macOS now uses it in Safari, Chrome and
  Firefox. My Arc 140V does, the GTX 1650 and the UHD 630 do not, and there macOS gets VP9 or H.264 as before. I compared 35 films
  bit by bit with a software decoder, and all are equal. Two more change their size on the way and are scaled as they should be.
- **The graphics card encodes films.** Programs of macOS that ask for a hardware encoder get one for H.264 and HEVC: exports of
  films from Finder and QuickTime, HEIC pictures, video calls. In 1080p my GTX 1650 makes about 120 pictures a second in H.264 and
  85 in HEVC, the Arc 140V 50 to 80 and 45 to 75. macOS on the processor makes 34 and 6. It works with the drivers of Intel and
  NVIDIA through Windows itself, so nothing has to be installed. The UHD 630 has no such encoder in its driver, and macOS encodes
  on the processor there, as before. Browsers encode on the processor too.
- **Films in 4K keep their pace.** The card now works on up to three pictures at once instead of one after the other. Alone,
  without macOS around it, that is 2 to 3 times faster: 391 instead of 120 pictures a second for VP9 in 4K, 216 instead of 69 for
  AV1.

## 0.1.3

- **A report of a slow macOS says what is slow.** Save it while macOS stutters: WSmacOS then watches the picture for five seconds and
  writes down how long the graphics card needed for each frame, and how busy the card and its own threads were.
- **Shaders that calculate run faster.** The graphics library now writes them in the form that the drivers of Windows handle best. The
  pictures and numbers stay the same. This helps programs that let the graphics card calculate: picture filters, machine learning,
  ray tracing. It does not change the speed of the desktop. All numbers are for single shaders, against 0.1.2:
  - Apple's filters of 7x7 or 9x9 pixels for colour pictures are 4 to 5 times faster on an Intel UHD 630, and 2.4 and 12 times on an Arc 140V.
  - Shaders that look numbers up in a long table are 6 times faster and more on a UHD 630, up to 28 times on a GTX 1650 and
    up to 27 times on an Arc 140V. A table of 32 KB was refused by all three before.
  - Sums over a group of threads are 2 to 19 times faster with Intel graphics. NVIDIA was fast there already.
  - Loops in which the threads wait for each other are up to 25 times faster on an Arc 140V, 5 times on a UHD 630 and 1.9 times on a
    GTX 1650. Vectors in the memory that such threads share are up to 3.6 times faster on the GTX 1650.
- **Pictures that a program loads arrive whole with Intel graphics.** When a program made a picture for the graphics card and filled it
  in the same moment, parts of it could stay black. I compared over 8,000 such pictures byte by byte on an Arc 140V and over 4,000 on a
  UHD 630, and all are right now. Cards with memory of their own, such as the GTX 1650, did not have this.
- **Round corners with Iris Xe.** Since 0.1.2 Intel graphics read the picture in place while it is drawn. On an Iris Xe small
  blocks of round corners and of the buttons of a window came out in the old colour. That shortcut now stays with the generation where
  I checked it, the Arc 140V. Intel graphics before it make a copy again, as in 0.1.1, so the corners should be whole. I do not have an
  Iris Xe, so please write if you still see it.
- **macOS knows where you are.** Maps, Weather and other programs get the location of Windows. A Mac finds it with its Wi-Fi card, and
  the machine has none, so Maps said that it cannot determine your location. Turn on Location Services in macOS, under System Settings >
  Privacy & Security. Windows is not asked before that, macOS still asks you for each program, and **Devices for macOS > Location** or
  `--no-location` turns it off. It is as exact as Windows itself.
- **Alt+Tab switches between the windows of Windows**, also out of macOS. It went to macOS before, which has nothing on it: its own
  programs switch with the Windows key and Tab. Ctrl+Alt+Win gives the whole keyboard back to Windows as before, and the window says
  so while macOS starts.
- **"Show macOS" always has a window to show**, also when macOS was started with `start --no-window`.

## 0.1.2

- **No more copies of pictures on Intel graphics.** The blur of macOS reads the picture that it is drawing. Intel's driver can do that
  in place, but the graphics library insisted on one extension that this driver does not have, so each time the whole picture was
  copied first. A log from an Iris Xe had 29 GB of such copies in 40 minutes. On my Arc 140V they are gone, and simple drawing is up
  to twice as fast. NVIDIA never needed them, and the older UHD 630 cannot do without them.
- **Very large compute shaders work.** Up to 0.1.1 macOS got an error for them, because a part of the graphics library was missing in
  my package. They are compiled in a process of their own, with at most 3 GB of memory.
- **Missing pictures with Intel graphics.** Some programs draw a small picture with smooth edges into memory that they read
  themselves. With graphics inside the processor that picture stayed empty.
- **Reports say more about graphics.** What the graphics card can do, which films it decodes, the warnings of the graphics library and
  each shader that took the driver longer than a second are in the log now, the shader as a number, not by its name.
- **A shorter start with Intel Arc.** WSmacOS prepares the graphics card while Hyper-V makes the machine, no longer after it. With an
  Arc 140V macOS answers about a second sooner. A GTX 1650 was ready in time before, so nothing changes there.
- **Smoother first hours on a new computer.** Shaders are prepared once for each graphics card. That work now steps back behind macOS
  and your programs as long as nothing waits for it, and the translation is about a quarter faster.
- **No screen saver in a new macOS.** Apple's plays a film after 20 minutes, also when nobody can see the window. On my laptop with a
  Core i7-9750H that took about 70 % of one core, and a quiet desktop takes about 10 %. A macOS that you already have keeps its
  setting: System Settings › Lock Screen.
- **The installation shows that it works** while Apple's installer copies and checks its package. The bar stood still for almost three
  minutes there.
- **Another user in macOS**: WSmacOS took the first user of the installation when nobody was logged in yet. When that one had been removed, the drive in Windows did not come, and commands and installations before the login failed. Now it takes whoever logs in by itself, or the oldest account.
- **"Log in automatically"** is a choice when you install macOS, on by default. Without it, macOS asks for the password at each start. On the command line it is `--no-auto-login`.
- **"Hide macOS"**: the button "Show macOS" changes its text while the window of macOS can be seen, and then hides it. macOS runs on. The menu of the icon does the same.
- **The button Update appears at once.** WSmacOS now looks for a new version at every start, not only once a day. The icon next to the clock shows it with a dot, and its menu has the update as the first item.
- **More memory for macOS when Windows needs much of its own.** macOS then got the next smaller size of the menu, for example 8 GB instead
  of 12. Now it gets every whole gigabyte that fits, 10 or 11 in that case. The window and the icon say how much it was, not only the log.
- **Microphone or camera off in Windows' privacy settings**: the icon tells you once, also when the window is hidden. A camera that
  Windows blocked at the start was missing in macOS without a word. It comes by itself now as soon as you allow it.
- **The end of WSmacOS after macOS has turned off**: in rare cases the program stopped with an error in its log at that moment. macOS
  was off already by then.

## 0.1.1

Recommended update for 0.1.0 users: improves memory handling, startup reliability and disk write retries under heavy memory pressure.

- **Disk write retries.** When Hyper-V temporarily refuses a write under heavy memory pressure, the disk driver now retries it instead of returning success early.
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
