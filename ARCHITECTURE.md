# WSmacOS - Architecture

Goal: macOS Tahoe 26 (x86-64) on Windows 10/11 x64, on **pure Hyper-V**, from one signed C++23 executable with
the same install-and-forget experience as WSA-Next. No QEMU, no .NET, no Python, no PowerShell at run time.

Every statement below is marked **[measured]**, **[documented]** or **[open]**. An open item is a task, not a fact.

## 1. The decision: Hyper-V, with our own GPU device

| | QEMU + WHPX (every existing project) | WSmacOS |
|---|---|---|
| Virtual machine | user-mode emulator; device exits go through QEMU | Host Compute System (HCS), the API WSL and WSA use |
| Disk and network | emulated or virtio | Hyper-V synthetic devices over VMBus |
| GPU | PCI device inside QEMU | the same kind of PCI device, hosted by `WSmacOS.exe` through Microsoft's Host Device Virtualization (HDV) API |
| Shipped code | QEMU, firmware, launcher | one executable and one GPU library |

An earlier draft claimed Hyper-V has no API for a custom paravirtual PCI device. That is wrong. HDV is public
(`hypervdevicevirtualization.h`, `vmdevicehost.dll`), and WSL's virtio devices are built on it.

Probe results on a ThinkPad with a Core Ultra 7 258V (Lunar Lake) and Arc 140V, 2026-12-23, Linux test guest:

| What | Result |
|---|---|
| Own PCI display device `1234:5247` in an HCS VM | enumerated by the guest **[measured]** |
| 1 GiB shared region (BAR2, section backed) | both sides see each other's writes **[measured]** |
| Guest write speed to the region, write-combined | 94 GB/s **[measured]** |
| Doorbell to a waiting host thread and back | 15-18 us average, 0 of 2000 lost per run **[measured]** |
| Trapped register read | 20-27 us **[measured]** |
| MSI-X from our device to the guest | works with macOS, see below **[measured]** |

Results with macOS Tahoe 26 (recovery) on the same machine, 2026-12-23:

| What | Result |
|---|---|
| Recovery GUI, 4 CPUs, disk, network, keyboard, mouse (Hyper-V Manager VM) | works with our driver fixes **[measured]** |
| The same recovery image started through HCS by our own program, no Hyper-V Manager VM | boots to the GUI **[measured]** |
| Our PCI device in macOS | all BARs assigned; ReimsGraphics binds and reads the registers **[measured]** |
| The graphics library in our process, built with plain MSVC | macOS Recovery drawn on our card at 1920x1080, no Hyper-V video device in the machine **[measured]** |
| MSI-X from our devices (`HdvDeliverGuestInterrupt`) | 38 of 38 delivered in a 62 s run of `WSmacOS.exe` **[measured]** |
| Our keyboard, PCI `1234:5249`, driver in our MacHyperVSupport | 170 of 170 key events taken, text typed correctly **[measured]** |
| Installer application fed as a raw tar on a fixed VHD | unpacked in Recovery, `startosinstall --usage` runs **[measured]** |
| Guest restart in `WSmacOS.exe` | a new machine starts in 62 ms, window and devices stay; a UEFI variable written before is still there (`.vmgs`) **[measured]** |
| Network adapter on the "Default Switch" through HCN | address by DHCP, Apple's servers answer; the adapter is removed at the end **[measured]** |
| Full installation of Tahoe 26.7.5, started from Recovery by script | works: 5 min in Recovery, 11.5 min unpacking with 4 CPUs, under 1 min for the last step **[measured]** |
| Drawing done by Metal instead of the CPU | the desktop runs on it; "Metal 3" on Arc 140V **[measured]** |
| Metal test program in macOS on Arc 140V, every result checked | 1164 GFLOPS, 24,059 pictures/s of 20,000 small triangles, 6,276 pictures/s of 2,000 draw calls, 133 us for an empty round trip, 31 GB/s copies (one run) **[measured]** |
| Idle desktop, 6 CPUs | `WSmacOS.exe` 0.0 % of a core, all virtual processors together about 10 % of one **[measured]** |
| Pointer in the library's window | our device takes places and buttons in one register read; moving and clicking work live in our window **[measured]** |
| Sound: our virtio sound device with Apple's own driver, played by WASAPI | 48 kHz stereo, clean; Safari plays films, which it refuses without a sound device **[measured]** |
| Copies the GPU library makes per desktop picture on Arc 140V | 1.7 MB, 90 MB before our three patches **[measured]** |
| Pictures copied because a program reads what it draws, a session of the desktop on Arc 140V | none; 0.5 to 8.5 GB before (section "Reading the picture that is being drawn") **[measured]** |
| `commit` of a Metal command buffer, its doorbell an event that Hyper-V sets by itself | 5-14 us, and 35-50 us after 8 ms of rest; 31-35 and 140-165 us when the write came to our process **[measured]** |
| Moving desktop | 58-60 pictures/s; the chip takes 13-16 W, 4.4 W idle **[measured]** |
| Films decoded by the card inside macOS: H.264 and HEVC everywhere, VP9 and AV1 in Safari, Chrome and Firefox (section "Films") | bit-exact **[measured]** |
| Films encoded by the card inside macOS: H.264 and HEVC (section "Films") | on Intel and NVIDIA alike, each picture decoded back and held against its source **[measured]** |
| The guest's RAM mapped into our process (`HdvCreateGuestMemoryAperture`) | 24 GB/s and coherent; the HDV read and write calls cost 54-75 us each **[measured]** |
| Folders of Windows in `/Volumes/My Shared Files`, through Apple's own virtiofs driver (section "Shared folders") | git, clang, SQLite and disk images work; 68 us for a question that Windows answers with no **[measured]** |
| Clipboard | works **[proven]**: text, pictures and files, both ways (`bridges/Clipboard`) |

Rules learned, all **[measured]**:

- Map the section when the guest enables memory decoding (command register, bit 1), never in the device's `Start`
  callback, and unmap it before a disable completes. Otherwise the VM worker process terminates.
- The guest bridge sends `ResourcesAssigned` before it writes the BARs and enables memory. In the other order every
  register read returns 0xFFFFFFFF and never reaches the device.
- Once enabled, memory decoding stays on. While a section is mapped, a disable and enable breaks the registers and
  doorbells. The guest bridge therefore answers BAR sizing from its own copies.
- `HdvInitializeDeviceHostEx` runs before the graphics library opens its window: HDV has to be the first to set the process's COM security (0x80070005 otherwise).
- A doorbell belongs in a BAR whose number is also its place among the BARs the device has. Registering looks for the
  memory range by address, `HdvUnregisterDoorbell` takes `ranges.at(BAR number)` (`vmvpci.dll`, build 26300): with BAR0,
  BAR2 and BAR4 a doorbell in BAR4 is never taken back (0x8007023E), a new one at its place is refused, and the first
  command of a later Metal queue wakes nobody. Our doorbell pages are in BAR1. The program tries one at the start; where
  Hyper-V does not take it back, every write comes to our process instead.
- Instance GUIDs of our devices differ in Data2 and Data3: Hyper-V makes the logical device number from them and refuses a second device otherwise (0xC0350005).
- The machine goes first at the end, then the device host, then the devices.

- The card is made on a thread of its own while Hyper-V makes the machine (`GraphicsDevice::Prepare`). Vulkan needs about a
  second for its device, and that used to come after the second Hyper-V needs. The library wants the addresses of the guest's
  memory, which exist only when the machine runs, so it gets reserved ones first and the real ones through its own call for
  moved memory. On a Core Ultra 7 258V with Arc 140V macOS answers after 6.7 to 8.0 s instead of 7.6 to 9.1. On a Core i7-9750H with
  GTX 1650 it is 12.4 to 14.3 s either way **[measured]**.
- A guest restart always ends an HCS machine. With `StopOnReset` the exit event says `StoppedOnReset`, and the host
  starts a new machine with the same disks, state file and devices.
- Each of these machines needs a network endpoint of its own: the old one stays attached to the machine that ended
  (0x803B0014). The MAC address is handed on.
- Apple's `AppleRTC` allocates 128 bytes for a clock with two ports, which is what Hyper-V has, and reads 8 more behind
  byte 176. XNU puts guard pages behind some of its blocks by chance, so about one start in 128 ended in a kernel panic
  **[measured once, then found in the code]**. We patch the two reads (`StayInsideTheClock`).
- The clock of the machine has to be in UTC (`Chipset.UseUtc`). With local time macOS starts hours off and jumps once
  the network corrects it.
- `Contents/SharedSupport/SharedSupport.dmg` of the installer application is the whole `InstallAssistant.pkg`, not the
  image inside it.
- `ramrod` (the installer's last step) and `watchdogd` look for `IOWatchdog`, which a VM does not have, and do without it
  only when `kern.hv_vmm_present` is 1. Our kernel patches hide the VM, so our RgfxGate shows it to these two, and to
  `bluetoothd`: it looked for the Bluetooth chip of the Mac's model, gave up and was started again every 31 s for ever.
- The virtual processors are threads of Windows, and Windows gives them **priority 1**, the lowest of all, as soon as they
  compute (WSL's too). One busy program for each processor of the computer stopped macOS altogether: not even the
  firmware of the machine got through its start in 40 s. Two fields of the machine's description change that,
  `EnableSchedulerAssist` and `DefaultVpCpuPriority`; neither is documented. With 9, one step above usual programs, macOS
  answers after 17 s while 12 programs keep all 8 processors busy (7 to 9 s on an idle computer). With 8 that takes over
  48 s: each of the thousands of steps between firmware and devices waits for its turn. The price of 9: when macOS computes on 6 of 8 processors and
  Windows wants more than the other two, a program in the background waits up to 27-45 ms (99 %) instead of 15. An idle
  macOS costs Windows nothing, and by default it has half of the processors **[measured]**.
- A processor of macOS with priority 1 also ends in a panic. It may hold a lock of the kernel when Windows takes it away; the
  others then spin for that lock, and the kernel gives up after 32 s. While a compiler kept Windows busy, macOS got 4 %
  of one processor for 105 s in a row **[measured]**. So the priority is not optional, and `Vmm::Run` has a list of
  descriptions, the best first, and writes into the log which one Windows took and why it refused the others. Windows 11
  26300 does not take the priority together with `AllowOvercommit=false` (memory in one go), 28000 does. Pinned memory
  (`PinBackingPages`, `BackingPageSize=Large`) goes together with it on both. Six GB on the i7-9750H: 2.1 s in one go,
  5.2 s pinned, 22.7 s page by page; twelve on the Core Ultra 7: 2 to 2.7 s in each way **[measured]**.
- Pinned memory costs Windows twice its size of what it can hold in place (`ResidentAvailablePages`): once for the machine
  and once for the view of it that our devices have. A machine of 8 GB takes 16.6 GB of that, page by page 8.4. Memory in
  one go counts once: 6 GB on the i7-9750H took 6.4 **[measured]**. Every read and write of any program needs a little of it. With 14 of 32 GB pinned, nothing was
  left: console programs ended with "Insufficient quota" (0x5AD) in the second in which macOS started. A graphics card
  without memory of its own needs it too, for its pictures lie in the memory of Windows: a 4K film on the display of the
  single windows held up to 5.5 GB in place. With 12 of 32 GB pinned for macOS, 39 MB were left, the driver refused an
  allocation and the Vulkan device was lost **[measured]**. So `Vmm::Run` asks Windows how much there is, and leaves 8 GB
  beside such a card and 2 GB beside one that has 3 GB or more of its own, or takes the memory page by page. With the same 12 GB and the same film 11 GB stayed free then **[measured]**.
- `vti=9` among the arguments of the kernel is Apple's own switch for virtual machines: locks are waited for 256 s, not 32.
  It is for a Windows that knows no priority for processors.
- The hypercall page is mapped at its first use, which must not happen with preemption off.
- `HcnCreateEndpoint` wants the network named in the document too (`HostComputeNetwork`), E_FAIL otherwise.
- The host refuses VMBus messages when many arrive at once, which is every start: 10 to 41 refusals, the longest for
  45 ms. A driver that gives up after 1 ms leaves the Mac without its network, and one that then frees the unfinished
  buffer waits forever. Our fork posts again for up to 10 s.
- Guest memory imported into Vulkan (`VK_EXT_external_memory_host`) can lose the first byte of each page while the
  import is made, if the guest writes meanwhile. The guest waits for the make.
- A command buffer must not complete before the surfaces it wrote are named to the guest's driver, otherwise the CPU
  reads the picture before.

- Every queue of the graphics device has an HDV doorbell bound to an event the library waits for, the control queue
  too. Only a write that asks for an answer on the spot (about 60 per second) still comes to our process. The control
  queue alone was 500 writes per second in a moving desktop, each of which stopped a CPU of the guest.
- `WSmacOS.exe` turns a machine off whose five runs in a row were shorter than 60 s: a system that cannot start
  restarts forever.

### Speed of our MacHyperVSupport fork

Recovery of Tahoe 26, 4 CPUs, 3 GB, Core Ultra 7 258V, 2026-12-23. Single runs, all **[measured]**:

| What | Original | Our fork |
|---|---|---|
| 4 KB random reads, 32 jobs | 10.9k/s | 52-67k/s |
| 1 MB sequential reads, 4 jobs | 3.6 GB/s | 8.7-10 GB/s |
| 1 GiB Windows to macOS, 1 / 4 connections | 1.32 / 1.23 s | 1.05 / 0.75 s |
| 1 GiB macOS to Windows, 1 / 4 connections | 3.44 / 5.47 s | 3.69 / 3.29 s |
| CPU time in the kernel for the latter | 3.2 / 19.9 s | 0.44 / 0.69 s |

What limited it:

- Storage reported one task at a time. Now up to 128, bounded by the ring size.
- Not speed, but data: when Hyper-V cannot get at the memory of a transfer, it answers with an SRB error and the SCSI
  status GOOD. The driver looked only at the latter, so macOS took a write for done that was never made. It now reports
  the transfer as failed, and macOS repeats it. With a test driver that names a wrong page in every 97th transfer, 84
  refusals leave 1.2 GB written meanwhile right in every byte; the driver of before ends in a panic **[measured]**.
- Every CPU was told to use virtual processor 0, and XNU drops I/O APIC vectors on every CPU but the first one. The
  SynIC interrupts now use the local APIC's thermal vector, which XNU delivers on each CPU.
- All channel writes went through one command gate. They now take a short spin lock around the copy into the ring.
- The network driver sent one packet per call without a queue, computed checksums itself and panicked without memory
  for a packet. It now takes batches from the interface's output queue and leaves segmentation (up to 64 KB) and
  checksums to Hyper-V (NVSP 5).

- macOS checks every page of a program and of its sealed system volume with SHA-256, and Apple's kernel knows no SHA
  instructions of Intel or AMD. At the start of the driver Apple's functions and ours get the same data; when the results
  agree, the driver puts its own into the tables of `corecrypto` that name the function. Apple's code stays as it is.
  Ours is 7 times faster than the one for AVX2 (4.1 against 0.6 GB/s), and 9 times faster than the one for SSSE3, which
  Apple takes on processors with AVX-512. With nothing in memory (6 CPUs, 26.7.5, three runs each):

| What | Apple's SHA-256 | SHA instructions |
|---|---|---|
| Reading 3.5 GB of system files | 316-334 MB/s | 626-685 MB/s |
| CPU time in the kernel for that | 8.0-8.3 s | 4.1-4.3 s |
| Starting 8 command-line programs | 1.87-2.04 s | 1.59-1.66 s |

macOS to Windows is limited by the Windows side: Linux in WSL reaches 5.4 / 2.7 s with the same server. After every
change of this code, 1664 MiB written by 16 jobs and 256 MiB sent over the network are compared byte by byte.

### Sound and other virtio devices

Tahoe for x86-64 carries Apple's own virtio drivers (`AppleVirtIO.kext`): sound, shared folders, trackpad, memory
balloon, sockets. We write the device side only (`src/virtio`, `src/audio`), as HDV devices. All **[measured]**:

- Apple's driver takes one MSI-X vector and a 4 KiB register page, and always sends indirect descriptor tables, even
  when the device does not offer them.
- A request that gets no answer stops the start of the whole system, so every request is answered, refused ones too.
- Descriptors come from an untrusted guest: every length and index is checked before use.
- The speaker and the microphone are two devices of one stream each, as they are two devices with two clocks in Windows.
  A headset that takes a second to open its microphone does not stop the music. The microphone of Windows is opened when a
  program of macOS records, never before; turned off in the menu, blocked by Windows or missing, it records silence at the
  right speed.
- Hyper-V takes the number of a device for its interrupts from the second and third part of the instance GUID. Two virtio
  devices of the same kind need different ones there, or the machine does not start (0xC0350005).

### Commands inside macOS

macOS 26 carries Apple's own agent for virtual machines, `/usr/libexec/AppleQEMUGuestAgent`, in Recovery, in the second
part of the installation and in the installed system. It listens on a virtio console port named `org.qemu.guest_agent.0`
and runs commands as root, with a terminal and with streams through virtio sockets. So nothing of ours is installed in
macOS, and no network, SSH or login is needed. `src/guest` holds the port (`AgentDevice`), the sockets (`SocketDevice`)
and the commands on top (`Process`, `Commands`); `WSmacOS.exe shell` is a terminal in macOS. All **[measured]**:

- The agent leaves at once when `kern.hv_vmm_present` is 0. RgfxGate shows the VM to it, and still hides it from the rest.
- It opens its port before its terminal is raw, and a command sent in between is lost without a trace (2 of 3 starts).
  A greeting (`guest-sync`) goes out every 100 ms until it is answered; only then is macOS said to be listening.

### Applications of macOS

`apps/MacApps` lists the applications of macOS, opens them, installs them from files of Windows and moves them to the
Trash. It is a client of the pipe above, so the window and the command line (`apps`, `open-app`, `install-app`,
`remove-app`) work the same way, in any process.

- **The list** comes from a script in macOS (`list.js`, run by Apple's `osascript`): 0.5 s for 67 applications. The
  icons are read from the `.icns` file of each application, 2 s for all of them. AppKit is asked only where there is
  none: on a new macOS its icons are empty, or take minutes, until `iconservicesagent` has built its store. Only icons
  that Windows does not have yet are asked for. List and icons stay beside the machine, for the time macOS is off.
- **Installing** streams the file through the pipe into a script of root (`install.sh`). It copies the application out
  of a disk image or an archive, or runs Apple's `installer` for a package. Whatever it does not understand, an image
  with a licence agreement or an installer with a window of its own, it opens in macOS for the person.
- **Gatekeeper is asked first** (`spctl --assess`), because files that come this way do not have the mark of a
  download. What macOS does not trust is installed only after a question that says who signed it, or that nobody did.
- **Opening** needs no administrator rights: the pipe takes this one request from whoever sits at the computer, all
  others only from administrators. So a shortcut on the desktop opens an application of macOS without a question, and
  only asks when it has to start macOS. From there it is 11 s until macOS answers **[measured]**.
- **A double click** on a `.dmg` or `.pkg` in Windows offers to install it, starting macOS if it is off. WSmacOS takes
  these types by itself only when no other program has them (`apps/FileTypes`), and the File menu gives them back.
- **A request can wait.** `patient` in it tells the server to hold it until macOS listens, so nobody asks again and again.

macOS has bash 3.2: a `case` inside `$( )` is a syntax error there, and passes every check on another system.

### Programs of macOS in windows of their own

`src/windows` and the helper `guest/WindowAgent.m`. A program of macOS has its windows on the desktop of Windows, and the desktop of
macOS stays where it is.

- **A second display that nobody sees.** Our graphics card has two connectors. The second one gets a display of 7680x4320 while
  there are such windows, and the helper lays them out on it side by side through Accessibility, so that none covers another. The
  picture of that display is a texture on the host already. The library cuts the rectangle of each window out of it, one pixel to one
  pixel, into textures that it shares with Direct3D 11 (`rvg_graphics_device_*cut*`), and `Pictures` shows each in a window of Windows
  through DirectComposition. Nothing is encoded, sent or copied through the memory of the processor. ScreenCaptureKit, the way that
  macOS offers, makes the pictures of its windows one after the other: ten windows had 1 to 12 a second each, against 57 to 65 for
  eight on the display **[measured]**.
- **The display comes and goes.** It costs 600 MB of the memory of the card, so it is unplugged after five minutes without a window,
  and plugged in again for the next one: 2.8 s until that is there, 0.7 s while the display is plugged in **[measured]**.
- **Corners and shadow are weighed, not guessed.** The helper lays a black and a white sheet under a window. The difference of the two
  pictures is how much each pixel lets through, which gives the round corners and the shadow exactly as macOS draws them. The frame is
  cut into nine pieces that fit every size, is kept by the radius of the corner that WindowServer names, and lies in a file for the
  next start. The shadow has a window of its own that lets the mouse through. A window that fills the screen has square corners, as
  Windows has: the row beside a corner goes on into it.
  Before a picture with a sheet counts, the sheet has to be seen all around the window and close beside it, since macOS may have
  painted one and not yet the other. A shadow that stays unknown leaves a line in the log, with the point that was in the way.
- **Palettes and questions** of a program, which macOS keeps on layers above its documents, are owned windows in Windows: over their
  document, in the order of macOS, minimised with it and without a button in the taskbar.
- **Little windows without a button or an edge**, which an application lists among its windows all the same, lie on the one they
  belong to, as "Restore pages?" of Chrome. "Hold ⌘Q to Quit" lies in the middle of the hidden display instead, far away from
  everything, so Windows shows it in the middle of the window below it.
- **The place of a window is not enough.** macOS gives each display a space of its own, and a window that is moved while a person logs
  in can be on one display by its coordinates and be drawn on the other. The helper compares both and moves such a window over and back,
  after half a second and then ever more rarely. It also looks after its own sheets, which macOS moves when a display comes.
- **Full screen of macOS** is a space of its own: macOS slides there, and the display shows one window and nothing else. Windows then
  covers the monitor with the window of that program, and the others keep their last picture. A display of 7680 x 4320 would only be
  scaled down on the way, so it changes to the size of the monitor meanwhile, and a page gets exactly the pixels it is seen with. The
  sizes of all monitors of Windows are among the modes of the display from the start, because of a trap: when our card changes its
  first mode instead, macOS takes the display away for 2 to 5 s, and everything on it moves. A change among the modes it knows takes
  half a second, and the whole way in or out 1.2 s **[measured]**.
- **What macOS shows on the way** is not to be believed: lists of windows without some of them, copies with the size of the display.
  The helper keeps to the window that covered the display so far, holds what it told Windows until the lists are right again, and
  then gives each window its size and its place back.
- **A film keeps the screen on.** The helper hears from the power management of macOS when a program asks for that, and Windows gets
  the same wish.
- **Whose turn it is.** Windows moves a window and macOS never knows, because on the invisible display it stays at its place. The size
  belongs to both: while the edge is dragged, macOS follows, and what it answers is the size. Its menus and pop-ups are windows of
  macOS too, so each becomes one of Windows, at the same place beside its own.
- **The pointer and the keys** go through the tablet and the keyboard that macOS has from us anyway, to the place on the second
  display. A click that comes before macOS has brought the window to the front waits for it.
- **The menu bar** of the program is cut out as well. The helper lays a grey ground under it, so that light and dark text can be told
  from it, and it appears above the window in the colours of Windows.
- **Everything that asks a program** through Accessibility runs in the queue of that program. A busy one answers late, and must not
  hold up the windows of the others.
- **Each application has an identity of its own** for the taskbar (`WSmacOS.App.<identifier>`), the same for its windows, its shortcut in
  the Start menu and its notifications. Windows therefore puts them together, and lets them be pinned.
- **Notifications** are read by the helper out of the database in which macOS keeps them, when that file changes. It is about 5 s
  behind **[measured]**.

The helper is started by a job of launchd in the session of the person who is logged in. Its place in the list for Accessibility is
written by root, so nobody is asked.

**A display that is not seen rests.** While the window with the desktop of macOS is hidden or minimised, the library refreshes
that display 15 times a second, and counts the refreshes between as if they had been. macOS draws the next picture only when the last
one is on the display, so whatever moves there costs less: Safari with an animated page took 24 % of a core and 20 % of the card for a
desktop that nobody saw. A longer rest saves more, but a program that draws from its main thread waits there for its next picture, and
with 4 refreshes a second its other work went on five times slower **[measured]**. The second display keeps its full rate.

- **Files of Windows let go over a window.** macOS gives files to a window only out of a drag, so the helper begins one there: a sheet
  as good as clear lies under the pointer, our input device presses its button, moves a pixel at a time and lets go. The file is
  named through a hidden shared folder, as on the clipboard. The button may be pressed only when the window server says that the
  sheet lies there, which takes one picture, and seconds right after the login. Even then the mouse may still go through it: 0.9
  seconds long in the first drag after a start **[measured]**, and a press on the desktop makes macOS move all windows aside. So the
  mouse moves over the sheet first, without a button, until the sheet has got an event that names it as the window below. A
  program that is busy does not look at files before they are let go, and takes none. So the helper asks it something first and
  waits for the answer, before the drag and again once it has begun: a Finder that was stopped for 9 seconds got its file
  half a second after it went on **[measured]**. The drag then stays over the window for 0.6 to 3 seconds, by how long the
  steps before took: a browser asks its page first. What no window takes is opened by the program, if it can show it - never
  run, which is what a terminal would do.
- **Files of macOS let go in Windows** (`windows/DragOut`, `bridges/MacFiles`). The helper watches the mouse of all programs and
  the count of the drag pasteboard: when that changes while the button is down, it reads the paths and says `carries`. Nothing
  happens until the mouse leaves our windows. Then Windows begins a drag of its own, copy only, while macOS still holds its one.
  Over one of our windows the drag of Windows ends and that of macOS goes on, so both ways are one movement. Let go in Windows,
  the files are at their place on the drive letter of macOS, or are brought into a folder of ours first, and macOS gets Escape and
  the end of the button 80 ms later, so nothing moves there. 300 MB, a folder in a folder and Polish letters arrived with the
  same SHA-256, with the drive letter and without it **[measured]**.
- **Finder knows a drag by its number alone**, and each program counts its own drags. A second drag with the number of the last one
  made it copy the files of the last one again **[measured]**. The clipboard that all drags share has one count for all
  programs, so the helper raises its own number to that before each drag: no other program has got that far.
- **A drag offers Finder a copy and nothing else.** Where links were allowed too, Finder made an alias of the file in Windows, which
  leads nowhere once that is gone. Other programs may also take the file as they like, or a terminal would refuse it, but links
  are offered to nobody. Whose window it is counts at the press and not when the files were let go: right after the login the
  windows of the last session come and go within that second.
- **The same over the whole desktop of macOS.** That window belongs to SDL, which takes files through OLE, and OLE lets nothing through
  from Explorer to a program with more rights. So its window procedure is ours, takes `WM_DROPFILES`, and moves the mouse there: what
  the library then says is the place on the display of macOS. The helper finds out whose window lies there. macOS has one
  pointer for both displays, and it may be on the other one, so the library is told of each step, as with the mouse of the person.
  While macOS still covers its desktop after the login, the files wait for the end of that. The helper starts with the first files, and the second
  display is plugged in only for windows of single programs.
- **The screen of macOS and its lock.** After 20 minutes without a hand on it macOS shows its screen saver and locks itself, and it does so
  too when only windows of single programs are used, or none. While such windows stand on the desktop, the helper holds the
  assertion that a film player holds, so neither comes; the lock of Windows is before them. Otherwise macOS does what its owner has
  chosen. A program asked for while macOS is locked brings the whole picture with the question for the password, and that goes
  away again once it is unlocked.

### Icons of files for macOS in Explorer

`WSmacOSThumb.dll` (`src/thumbnail`) is a thumbnail provider: Explorer hands it a file as a stream, in a process of its own, and gets
a picture back. The kind is told by the contents, not by the name.

- **A disk image** is read without being unpacked: only the blocks that hold the tables of HFS+ or APFS, the property list of the
  application and its icon. Images may be packed with zlib, bzip2, ADC, LZFSE or xz (`src/image`).
- **A package** is a xar archive with a cpio archive in it, packed with gzip or xz. It is unpacked from the front until the icon of the
  application has come. For Apple's installer of macOS, 18 GB, that takes 0.8 s, for most files 30 to 200 ms **[measured]**.
- **Documents of Pages, Numbers and Keynote** are ZIP archives with a picture of the first page.
- **The margin** that macOS leaves around its icons is cut off, for Windows has none, and the icon would look small beside others.

It is registered for the person who uses WSmacOS, not for the computer, together with the types `.dmg` and `.pkg`, and never over
another provider. 16,000 damaged copies of real files brought none of the decoders down **[measured]**.

### Installation

`WSmacOS.exe install`, from the window or the command line, needs a user name and a password and asks nothing else:

1. **Loading** (`net`, `image`). Recovery (0.9 GB) and `InstallAssistant.pkg` (18 GB) come from Apple's servers. The first
   is checked against Apple's signature, the second against the checksums that Apple's catalog names. An interrupted
   download goes on where it was; damaged pieces are loaded again.
2. **Disks** (`setup/Disks`, `setup/BootDisk`). An empty VHDX for macOS in the folder `setup`, and a FAT32 disk with our
   boot loader, Apple's Recovery and an identity made on this computer.
   The identity (`setup/Identity`, `machine.json`) is a serial number, one of the main board, a UUID and a network address. The serial
   numbers begin with `WSM`, which no Mac of Apple does, so they cannot be those of somebody else. **[measured]** Apple's server
   registered most services of an account with them and answered 6001 for iMessage; macOS stores that as registration error 31 and
   turns the service off. Which property it refuses the answer does not say. Whoever has a Mac can give macOS the numbers of that
   one, in the window of the installation or with `WSmacOS.exe identity`. WSmacOS checks only their form and makes up none.
3. **Installing** (`setup/Installer`, `setup/setup.sh`). The package is shared with the machine as a folder. A script goes
   in through Apple's agent: it formats the disk, puts the installer on it and starts `startosinstall`. It is sent again
   at every start of the machine and looks which part of the installation is running.
4. **The last step** adds the user, sets language, time zone, keyboard and the automatic login, and turns macOS off. Only then the disk
   leaves the folder `setup`: a machine folder with `macos.vhdx` in it is a complete one.

Rules learned, all **[measured]**:

- `BaseSystem.dmg` is one HFS+ volume in 2348 zlib pieces. Windows takes the kernel out of it (0.6 s) and the kernel gets
  the whole image in memory, as from Apple's own loader. A loader that reads it through the firmware
  unpacks a piece anew for every small read and needs 75 to 120 s for the same.
- Apple's installer writes its package to the disk and reads all of it back to check it, without a word: 170 s at one place of
  the bar. The disk driver of macOS counts both, together 2.3 times the package, and the script tells that number every 4 s.
- The screen saver is off for the new user. It plays a film after 20 minutes, in a window that may be hidden: on a Core i7-9750H
  `vmmem`, `WSmacOS.exe`, `System` and `dwm` together take 66 to 80 % of one core then, and 9 to 11 % at a quiet desktop.
  It also locks macOS, and the lock screen plays the same film; the lock of Windows stands before both. The animated wallpaper needs
  no such care: it comes to rest by itself, and a still picture in its place saved nothing.
- The script never formats a disk that already has something on it.
- Recovery and the second part run from the same system, down to the files in `/`. The arguments of the kernel tell
  which one it is: only the installer names its disk image there. Every wait in the script ends with a message.
- `sysadminctl -autologin` fails before the first login (error 22), so `/etc/kcpassword` is written directly.
- The settings of a user who has never logged in are written as files; `defaults` in that user's name writes nothing.
- Apple's licence is shown by macOS itself at the first start, in the user's language, and the user accepts it there.
  We leave it that way on purpose.

Measured on a Core Ultra 7 258V with Apple's files already loaded, 6 processors and 8 GB: 14 minutes and 56 seconds from the start of
the program to an installed macOS that is turned off. The first start takes about 3 minutes to a quiet desktop, the later ones show
the Dock after 12 to 16 seconds.

### A lost graphics card

A driver that starts anew takes the Vulkan device away from every program, and a process never gets it back. macOS itself runs on
and knows nothing. WSmacOS asks, also where only windows of single programs are on the screen, and **Restart macOS** does this:

1. macOS turns off as usual. A program in it that waits for the card for ever would stop that, so after 12 s `shutdown` goes on without
   it, and when macOS is still there after 60 s, WSmacOS offers to cut the power.
2. The process of the machine gives back what it has from Windows: USB devices, the drive, the network. The card is the exception. In
   one of five tries the graphics library waited 30 s for work that the driver never finished, so nothing of the card is waited for.
   In another two of twelve the driver of Intel wrote to address 0 while it was reset, on a thread that was drawing. Such a fault
   would end the process, and with it the power of macOS. `Journal::Survive` keeps only that thread from going on, for good, and
   treats the card as lost. Faults elsewhere, in the heap of Windows above all, still end the process.
3. The process ends with an exit code of its own, and the window starts a new one, with the application that was in front if the
   desktop of macOS was not shown.

Tried with `dxcap -forcetdr`, which resets the driver: macOS was off after 23 to 33 s, and the window of the program was back
after about a minute **[measured]**.

### Turning off

Nothing the person does in Windows cuts the power of a running macOS without asking. All **[measured]**:

| What happens in Windows | What macOS gets |
|---|---|
| The window is closed | macOS asks in its own words and language, and turns off by itself after 60 s |
| "Turn off" in WSmacOS, `stop`, Ctrl+C | turns off without that question; programs save, or ask about unsaved work |
| Windows restarts, shuts down or signs out | the same; Windows is held meanwhile and shows why |
| The graphics card is lost (driver reset) | macOS runs on without a picture; WSmacOS says so and offers to start it again, see below |
| macOS does not answer (it still starts) | WSmacOS asks before it cuts the power |
| A program in macOS does not end within a minute, as with a question open | macOS stays on, by its own rule; WSmacOS names the program and offers to turn off anyway: all programs are asked once more, and after 12 s `shutdown` goes on without them |
| A program in macOS does not close its window | after 6.8 s WSmacOS asks whether to end it, as Windows does; what is not saved in it is lost |
| `stop --now`, a second Ctrl+C, the console closes | the power is cut |
| WSmacOS.exe itself is ended by force | the power is cut; the next start ends what is left of the machine in 0.4 s and goes on |

The way in is `loginwindow`, asked by an Apple event in the name of the person at the desktop (`rsdn` with the question,
`shut` without); that needs no permission. While the screen is locked `loginwindow` refuses `rsdn`, so `shut` follows.
The agent's own `guest-shutdown` calls `reboot3` and gives programs no chance. Programs that the agent starts have no `PATH`.

The script that asks stays and listens: `loginwindow` announces `com.apple.logoutInterrupted` with the program that did not
end, about 45 s after the question **[measured]**. Its name goes into the settings of the user (`MachineStays`), whose
change wakes the window and a waiting `stop`; nothing polls. One program never ends by itself: the assistant that macOS
shows after an update. While it runs, `shutdown -h now` is used at once (turned off after 10 s, before that never).

Apple's `launchd` ends all services in less than a second, then waits 5 s for each one that does not end, and after 2 s has
a report written about them (`spindump`, `heap`), which takes 2 more. That report once ended in a kernel panic
(`phys_attribute_test`, called by `heap`) **[measured]**. So:

- The script that listens ends together with the Finder, the last program to go. `diskarbitrationd` serves everybody who uses
  `NSWorkspace`, and macOS waited for our script.
- `wifip2pd` does not end without a Wi-Fi card, and there is none: it is taken out at each start, until the next one.
- `launchd_shutdown_report_timeout=600` among the arguments of the kernel, Apple's own switch, leaves out the report.
- macOS starts again after a panic. When it was asked to turn off and all programs had ended, WSmacOS leaves it off.

macOS names the blocks it no longer uses (UNMAP; Apple's SCSI driver turns it on for Hyper-V's disk by itself), but
Hyper-V keeps them in the VHDX until it is compacted. That is done after every proper shutdown and after the
installation, without reading the disk: 4.6 s for 17 GB (37.6 to 20.9 GB after an installation) **[measured]**.

Closing the window of WSmacOS itself leaves macOS running: the window hides behind its icon in the notification area
(`gui/TrayIcon`), whose menu has every choice that does not need the window, the applications of macOS among them. One
process owns window and icon. It ends with macOS when the window is hidden, so nothing stays in the background. Without
the icon, the process ends with its window and the next one finds the machine.

### Shared folders

The device is `src/share`: `FolderDevice` (virtio), `FolderServer` (FUSE), `WindowsFile` (NTFS and the others), `Names`.
Apple's driver mounts it by itself. It was made for a host that never changes a file behind its back, so our
MacHyperVSupport puts a step in front of 15 of its operations. Found by disassembly and all **[measured]**:

| Apple's driver | With our step |
|---|---|
| never drops what macOS has in memory of a file that was changed in Windows | the server counts foreign changes; a new count drops it |
| believes names and attributes for whole seconds, the kernel for longer | Windows is asked again after 1 ms, for directories and running reads after 10 ms |
| does not write what a program changed through a mapping, nor writes with `O_SYNC` | written |
| makes a second vnode, with contents of its own, for a second name or a second thread | one vnode for each file |
| keeps a file open for good once it was mapped twice | closed |
| renames a file only in the directory it was first found in | everywhere |

Rules for the server:

- The number of a file is only good for ever on NTFS and ReFS. ext4 behind `\\wsl.localhost` gives it to the next file at
  once, exFAT changes it when a file moves. There a number is asked for once more before two files are taken for one.
- `\\wsl.localhost` removes by name when the last handle is closed, and takes a new file of that name along. An open file
  that loses its name is therefore put aside, hidden, and removed after it was closed.
- Windows moves no directory while a file in it is open. Those that only macOS has open are closed for that moment and
  opened again; a program of Windows that reads there still prevents it.
- exFAT reports success for a change between large and small letters and does nothing; two steps do it.
- Hard links and symbolic links are refused where Windows cannot make them (exFAT, WSL).
- The list of folders changes while macOS runs. The process of the machine waits for a change of the settings in the
  registry (`Settings::Watch`), so it does not matter who made it. Every request holds a lock shared; the change holds it
  alone. A folder that is taken away closes its open files, and one that becomes read-only refuses writes to files that
  were opened before, too. The clipboard is switched the same way.
- **Files on the clipboard** use the same device. Their folder is shared read-only under a hidden name (`.WSmacOS <n>`), is in no
  listing, and macOS learns of nothing in it but the files that were copied (`Folder::only`). So Finder reads them where they are.
  The last 64 such offers stay, because a copy may still be under way. Each has numbers of its own for its files. Apple's driver
  knows a file again by its number alone: with the number that Windows gives, a second offer out of the same folder was the first
  one again, without the new files **[measured]**. The other direction has one hidden folder that macOS may
  write into, `%LOCALAPPDATA%\WSmacOS\Clipboard`. A program of ours in macOS copies up to 256 MB into it at once. For more, the
  clipboard names the files where they are on the drive with the files of macOS (`Drive::Find`), and Explorer copies them itself: 1.2 GB
  in 1.5 to 4.2 seconds **[measured]**, each marked by Windows as from another computer, as everything from a network drive. A copy
  gets the name that Explorer is given, so letters and their accents are put together in it as Windows writes them. Without that
  drive, for files outside the home folder and for names that Windows does not allow, the program in macOS copies them too, but only
  when a program of Windows asks for them (`WM_RENDERFORMAT`), and that one waits meanwhile. The last three are kept while they may be
  pasted.

Open: `tail -f` and file watchers in macOS hear nothing of changes made in Windows (`tail -F` does).

### Location

macOS finds its position from the Wi-Fi networks around it, and the machine has none. So it gets the one of Windows
(`bridges/Location`, `bridges/location.sh`), and all that follows is Apple's: which program may know it, and the arrow in the
menu bar.

- `locationd` can start with a position from its own settings, `SimulatedLocationLatitude`, `...Longitude`, `...Accuracy` and
  `...Type` in the preferences of its account. It then hands that one to every program that may have it. Programs can see
  that a position was given this way (`isSimulatedBySoftware`), and one that wants a real satellite may refuse it.
- A new position means a new start of `locationd`. Maps and Weather follow it while they are open **[measured]**. That
  happens when Windows is more than 250 m away from the last one, or knows it twice as well.
- Apple's maps look for a Wi-Fi card first and say "This Mac cannot determine your current location because it does not have
  Wi-Fi" without one. Their setting `MapsIgnoreDisabledWifi` ends that.
- Windows is asked only while the person has Location Services switched on in macOS (`com.apple.locationd/Prefs` tells of a
  change). So no position is read, and no icon for it shown in Windows, for a macOS that does not use it.
- A program does not hear from Windows that the person has switched the location off: `RequestAccessAsync` says "allowed" and
  nothing ever comes, or it waits for an answer **[measured]**. The three switches in the registry are read instead, and
  followed.
- macOS would take its time zone from the position as well. Windows can be wrong by a continent, with the hotspot of a phone or
  a VPN **[measured]**, so this one automatism is switched off when the first position comes, unless the person has chosen it.
- The position goes through the pipe of the guest agent. It is in no log and no report, only how exact it is. It stays in the
  settings of `locationd`, which only root and that account can read, until the next one comes or the person switches the location off.

### Files of macOS as a drive in Windows

Windows never touches the APFS volume of a running macOS. macOS serves the user's folder itself, with its own
`/usr/sbin/smbd`, and Windows gives the share a letter (`bridges/Drive`, `bridges/DriveLetter`, `bridges/drive.sh`). Off
unless the user turns it on; it can be switched while macOS runs.

- The network between the two is the internal one of the virtual machine. "File Sharing" of macOS stays as the user has
  it: `smbd -ports 445` runs as a child of our script, or the one that is there already is used.
- The password has 160 random bits, is new at every start and is stored nowhere. macOS gets only its MD4, the key that SMB
  works with, through the pipe of the guest agent.
- macOS looks for that key among the Kerberos keys of the account (type 23), not in `SMB-NT` of its password hashes:
  with the second place alone it refuses the login **[measured]**. The script puts it there and leaves the password of
  the user alone. What was there before is kept in a file for root and comes back at the end, or at the next start
  when macOS was cut off. An account that was made while macOS installed itself has no such keys at all, and may not get
  any for days; then the script makes the set, and takes it away again.
- Windows keeps drives for each logon session, and an elevated program has another one than Explorer. So the letter is
  made in both. It is the one of the last time when that is free, else the last free one of the alphabet.
- A program that waits for a file on the drive holds up everything else that touches it, for up to a minute when the
  server is gone. So the letter leaves first: `loginwindow` announces that macOS begins to turn off, both sessions let the
  drive go, and a connection that is still busy after 1 s (0.2 s when macOS is gone already) is cut. A program that was
  writing gets its error 1 s after a power cut **[measured]**. When macOS stays on after all, the letter is back at once.
- Each start gives macOS one more address, a random one of the internal network, and the server is reached there. Windows
  keeps a connection with an open file for its address, with the old password, and for half a minute the new one failed or
  was a letter without files **[measured]**.

### Films

macOS hands H.264 and HEVC to the graphics driver; on the host we decode them with Direct3D 11's video decoder, which
is part of Windows and works with every vendor's driver, instead of a bundled VA-API and Mesa. The picture is drawn by
the GPU into the texture macOS's surface lies on, so the CPU touches none of it.

| Check on Arc 140V | Result |
|---|---|
| 21 H.264 and 29 HEVC checks, to 4K, against software decoders, MD5 of every picture | all equal **[measured]** |
| The same pictures read by a second device from the shared textures | all equal **[measured]** |
| HEVC with 16-sample coding blocks | equal to the encoder's own hashes; ffmpeg's software decode is the one that differs **[measured]** |
| 49 films, six at once, each picture against the one from a run alone | Arc 140V and GTX 1650: all equal. UHD 630 (31.0.101.2127): all but one pair, a VP9 film of 8 bits beside one of 10 bits. Its video engine stalls and the second film has wrong pictures, also when two programs play them, so it is the driver **[measured]**. Whether a site ever sends 10 bits to a macOS without an HDR display is **[open]** |
| A Windows whose Direct3D offers no HEVC, as on some laptops | macOS finds no decoder in the card and decodes itself, all pictures equal: 300 a second at 720p, 37 at 4K, with 4 processors **[measured]** |
| AMD, uneven HEVC tiles | **[open]** |

VP9 and AV1, the formats of YouTube, have no way through the graphics driver of an x86-64 Mac. They go through
VideoToolbox's paravirtual service instead, which our guest driver publishes. A program that opens it loses the driver's
hardware H.264 and must decode asynchronously, so only the processes of browsers get in: WebKit's, those of every browser
built on Chromium, and Firefox's. The sandbox of a browser asks every device above a connection for its class. The service
hangs below the graphics device for that reason, where all three are let in with their sandboxes on. The host copies the
rows into the surface's pages, because Hyper-V gives no contiguous view of scattered guest pages.

AV1 is decoded with the same Direct3D 11 decoder where the card has it: Intel since the 11th generation and Arc, NVIDIA
since RTX 30, AMD in most cards since RX 6000. Elsewhere macOS is not told of AV1, and sites send VP9 or H.264. Up to three pictures are
in the card at once, so the next one does not wait for the last one to be copied.

| VP9 and AV1 in macOS on Arc 140V | Result |
|---|---|
| 16 streams of VP9 against libvpx, 37 of AV1 against dav1d, 8 and 10 bits, to 4K | all 16 and 35 equal; the two of AV1 that change their size are scaled, 47 to 138 dB **[measured]** |
| Decoding alone at 4K, pictures a second, one at a time and three at once | AV1 of 10 bits 69 and 216, VP9 120 and 391, HEVC 138 and 293 **[measured]** |
| Safari, VP9 at 60 pictures a second, 1080p / 4K | 8.8 / 9.8 % of a core; 31-35 / 115-120 % with its software decoder **[measured]** |
| Chrome at 60 pictures a second: VP9 and AV1 in 4K, H.264 in 1080p | no picture lost, 9 to 15 % of a core **[measured]** |
| Firefox on the GTX 1650, film of 60 pictures a second: VP9 in 1080p / HEVC and VP9 in 4K | no picture lost / about 45 of 60 shown **[measured]** |
| GTX 1650: H.264, HEVC and VP9 in Safari; it has no AV1, and macOS is not offered it | play at 60 pictures a second **[measured]** |

**Encoding.** Finder, QuickTime, `avconvert` and every program that asks VideoToolbox for a hardware encoder get one: H.264
Baseline, Main and High, HEVC Main and Main 10. The host encodes with Direct3D 12's video encoder, which is part of
Windows 11, so here too nothing of a card's vendor is in the package. macOS does the rate control itself and hands us each
picture with its QP. Drivers do not always do what the interface says, and this is what we do about it:

- Intel's driver writes 0 as the order count of every H.264 picture. We write each slice header again.
- It codes the pictures after one that is no reference from the wrong textures. It is told that every picture is one, and
  the bit is taken back in the finished slice.
- It takes no new bitrate in the middle of a stream. A stream with a bitrate of its own starts again with a key frame;
  macOS's own streams have a QP for each picture and do not need that.
- NVIDIA's driver keeps one HEVC picture as reference, not two. HEVC is offered there without reordered frames.
- It loses its place in H.264 when an order count has more than 8 bits, 128 pictures after a key frame. It gets the count
  modulo 256, as the stream has it.
- Intel's driver takes no H.264 level over 5.2, although it encodes the sizes. It gets the highest level it knows.

macOS scales pictures in Apple's own driver code where a driver lists a function for it. The guest driver lists that
function because video calls need it, and has no scaler behind it. It refuses such a request, and macOS scales with Metal.
The encoder of video calls asks for the same function for itself, which is told apart and taken.

| Encoding in macOS | Result |
|---|---|
| 1080p, H.264 / HEVC / HEVC Main 10, pictures a second | Arc 140V 52-80 / 44-75 / 69, GTX 1650 117-131 / 84-90 / 77 **[measured]** |
| The same with macOS's software encoder, H.264 / HEVC | 34 / 6 beside the Arc, HEVC 7.5 beside the GTX **[measured]** |
| 4K, H.264 / HEVC | Arc 140V 37 / 27, GTX 1650 53 / 28 **[measured]** |
| 600 pictures of 720p with one key frame at the start, H.264 at 5 Mbit/s | 35.6 dB on the Arc, 35.2 dB on the GTX, every picture decoded **[measured]** |
| Largest sizes tried in macOS | H.264 4096x2304 on both, 3840x3840 and HEVC 7680x4320 on the Arc **[measured]** |
| Export of a film in 4K to 1080p, and of one in 1080p to 720p | lowest picture 40 dB and 38 dB against the source, on both **[measured]** |
| Intel UHD 630, driver 31.0.101.2127 | its driver has no Direct3D 12 encoder, so macOS encodes in software as before **[measured]** |
| Browsers of macOS | encode in software: Apple's service for them waits wrongly on x86-64 for each picture **[measured]** |
| AMD, and Windows 10 | **[open]** |

### Reading the picture that is being drawn

The blur of macOS reads the pixels under it from the texture it draws into. Vulkan calls that an attachment feedback loop.
metal2vulkan asked for three extensions together: the layout of such a texture, local reads, and a dynamic state that turns
the loop on for one draw. Without all three it copied the texture before each read. NVIDIA's driver has the three. Intel's
driver for Arc (32.0.101.8991) has the first two and not the dynamic state, so every read cost a whole copy.

Without the dynamic state every render pipeline now takes the loop as a flag when it is made
(`VK_PIPELINE_CREATE_COLOR_ATTACHMENT_FEEDBACK_LOOP_BIT_EXT`), and nothing is set at a draw. The flag alone costs nothing on
Arc 140V, in every layout of the texture (50 blended layers: 586 to 588 pictures/s with it and without it).

| Arc 140V, medians of 6 runs, 1920x1080 | Copies | Loop by flag |
|---|---|---|
| Clear and one full screen triangle | 8,900 pictures/s | 18,400 |
| 20,000 small triangles | 11,300 pictures/s | 18,400 |
| 2,000 draw calls | 3,400 pictures/s | 4,000 |
| 50 blended full screen layers | 330 pictures/s | 380 |

All **[measured]**. The runs have to last seconds: in a test of 80 ms the copies looked faster, because they had already
raised the clock of the card. UHD 630 has none of the three and keeps the copies.

Iris Xe (Gen12, driver 32.0.101.7095) has the first two as well, and there the read in place is wrong: in pictures from a user of 0.1.2
([#2](https://github.com/wesmar/WSmacOS/issues/2)) round corners and the buttons of windows had blocks of a few pixels in the colour from
before the last draws. The log of that session counts 1,871,811 such reads. The driver answers the same as on Arc, so only the
generation tells them apart: Xe2 has no threads of 8 lanes, and its smallest subgroup is 16. Since 0.1.3 Intel graphics with a smaller one
copy again (`DriverBug::LoopReads`), the path that 0.1.1 took on the same computer. The cause is read from the pictures and the log, the
result on an Iris Xe is not confirmed yet **[open]**.

### Shaders the first time

A program of macOS brings its shaders as AIR, the library translates them to SPIR-V, and the driver of the card compiles
that. Both are kept in `%LOCALAPPDATA%\reims-vgpu` (128 MB at most), so it is the work of the first session on a computer. The
translations are made from Apple's shaders, so they cannot come with the program.

- The library answers macOS after the translation and lets the driver finish the pipeline later, on up to 5 threads of a
  computer with 8 processors. The first log from somebody else, a Core i5-1135G7 with Iris Xe, had **11.6 s for one compute
  pipeline and 45 s for twelve** in Intel's driver, 20 minutes after the start, when nobody waited for them.
- Those threads belong to a process one class above normal, because our devices answer the processors of macOS: 10,
  where macOS has 9 and the programs of Windows have 8. So the driver's compiler went before both. Now a pipeline that
  nobody waits for is finished at 8, and at 10 from the moment a command buffer asks for it. A timer of 1 ms in macOS, with
  5 such threads, 3 busy ones of Windows and 4 busy processors of macOS on a Core Ultra 7 258V: at worst 4 to 26 ms late
  before, 3.2 ms now. With a free processor there is no difference **[measured]**.
- **How long the driver compiles depends on the loops, and the loops stay as Apple asked.** AIR carries Metal's `#pragma unroll` as
  a hint of the loop, and the translator hands it on as `Unroll`, which Intel's compiler obeys whatever the size. We translated
  8,897 kernels from 114 libraries of macOS 26.7 and compiled the 420 largest on an Arc 140V without a Mac:
  `MPSRNNLSTMRecursionchar00_44_1`, with 79 such loops, took 34.9 s, and 3.1 s when the driver chose itself. That looked like a
  gain until we measured how the result runs. Such loops nearly always walk a small local array (3,778 of 4,539 in the 175
  largest cases), which the driver keeps in registers only once the loop is written out. Left to the driver, a kernel with 4x4
  blocks in such an array took 1,051 ms instead of 122 on a UHD 630, up to 7 % more on the Arc, and the same on a GTX 1650.
  A compilation happens once and is kept on the disk, the slower kernel would run for ever, so the hint is handed on
  **[measured]**.
- **The heaviest compute shaders get a process of their own.** A driver's compiler can take gigabytes for one of them, so the
  library compiles a kernel of more than 39,014 instructions, all calls written out, in a helper: 3 GB, 10 minutes, gone when its
  parent is gone. In its own project that is a second program. Here it is `WSmacOS.exe compile-shader`, because one program is
  one file to sign and to update. Up to 0.1.1 the helper was missing and macOS got an error for such a kernel. Of the 8,897
  kernels above exactly one is that heavy, so it concerns programs with large shaders of their own.
- What stays slow on Arc 140V: the encoder of ASTC textures in Apple's framework for spatial pictures (10 to 16 s for a
  function), and one fragment shader of Core Animation, 578 KB of SPIR-V, 6 s, which nobody waits for. Which pipeline took 11.6 s
  on the Iris Xe is unknown **[open]**: the log did not say. Since 0.1.2 it has every one above a second, not by its name, which
  belongs to the user's programs, but as a hash of its library and name, the same on every computer.
- **A skipped pass leaves only something missing on the screen.** On graphics with memory shared with the processor, a texture
  that macOS lays over its own memory stays there. The library refused to resolve a multisampled picture into such a texture and
  skipped the whole pass, so one picture of 300 x 300 stayed empty in every session on Intel. The resolve now goes through a copy
  there. Proven with 10 forms of such a texture on Arc 140V, UHD 630 and GTX 1650 **[measured]**. After each session with a new
  card the log is searched for refused drawing, because macOS itself reports nothing.
- On Windows every allocation of the library went to the heap of Windows; its authors use jemalloc on Linux and macOS for that
  reason. With mimalloc, 739 functions of Apple's own Metal libraries are translated in 650 ms instead of 835 on one
  processor, and in 185 instead of 255 on four **[measured, the same processor each time]**. Beyond that the profile of the
  translator is flat: its hottest function takes 3 %.

### Shaders in the form that drivers run fast

The same calculation can be written to SPIR-V in several ways, and the drivers of Windows differ by a factor of ten and more in
what they make of them. The library now writes five things in another form. Every number was measured in macOS with my own Metal
kernels or with Apple's Metal Performance Shaders, against 0.1.2, and every result has the same bits, but for sums of `float` and
`half` on Intel, whose last bits Metal leaves open **[measured]**.

| What | How it is written now | Arc 140V | UHD 630 | GTX 1650 |
|---|---|---|---|---|
| Sums, products and prefix sums over a SIMD group | the card's own subgroup arithmetic instead of five rounds of shuffles, on Intel only, because NVIDIA is equally fast both ways | 2.4 to 10 times faster | 2.2 to 19 | unchanged |
| Loops with a barrier that not every thread runs equally often | one thread clears the word in which the threads say that they still have work, and only those that have some write to it: an OR on Intel, whose driver joins them, a store elsewhere | 1.9 to 25 | 1.2 to 5 | 1.0 to 1.9 |
| Vectors in threadgroup memory | the index shows that a `float4` starts at a multiple of 16 bytes | unchanged | unchanged | up to 3.6 |
| Kernels that read up to 100 pixels and add them up afterwards | reads and sums take turns, eight pixels at a time, where the values would not fit into the registers | filters 7x7 and 9x9: 2.4 and 12 | filters 5x5 to 9x9: 1.6 to 5.3 | unchanged |
| Tables of constants of 2 KB and more | one copy in the memory of the card instead of one for each thread | 1.2 to 27 | 6 to 318 | 1.0 to 28 |

These are single shaders. A program gains as much as it uses them, and the desktop does not: 212 filters of Core Image with their
default settings give the same pictures in the same time as before.

What the measurements taught:

- **A subgroup operation in a kernel makes Intel's driver run it with 32 lanes**, also where the pipeline lets it choose. Apple's
  1x1 network convolution ran with 16 before and took twice as long with 32, because its values no longer fitted into the
  registers. So a kernel that has no such operation of its own gets none from us.
- **A table that a loop reads with its counter alone stays in the shader.** The driver writes the loop out and puts the numbers
  into the code. From memory the same loop takes 7 times as long on the Arc and the GTX 1650 and 12 times on the UHD 630. A uniform
  buffer is as fast as memory on Intel and 4 to 25 times slower on the GTX 1650.
- One case got slower, and it stays: a kernel that walks through a table of 4 KB in order, at the counter of its loop plus a part of
  the thread's number, takes 1.2 times as long on the Arc. The same kernel is 21 times faster on the UHD 630 and 1.7 to 2.2 times
  on the GTX 1650.
- A table of 32 KB made all three drivers refuse the kernel. It works now.
- Of 9,078 kernels in Apple's libraries, reading in turns changes 217 and needs an eighth of the memory for values that do not fit
  into the registers. Tables in memory change 17, and Intel's driver compiles these in 51 s instead of 85.
- The clock of the cards decides more than most changes. Times of the same library differ by 1.6 times from one start of macOS to
  the next on the UHD 630. So both forms run in turn in one session, and a difference below 1.2 is not counted.

### Pictures that a program fills itself

A graphics card inside the processor can read a picture where the program wrote it. For that the library imports the memory of macOS
into Vulkan by its address, the only way there is on Windows, and lays an image over it. Vulkan lets the first use of such an image
throw its bytes away, so the library copies them out, moves the image to its layout and copies them back. What the program writes
between the two copies is gone, and Intel's driver can also lose the first byte of single pages while it takes the memory. Metal knows
nothing of this: a program makes a texture and fills it with the next line **[measured]**:

| Filled right after it was made, Arc 140V | Wrong before | Wrong now |
|---|---|---|
| `MTLStorageModeManaged`, 1024 x 1024 | 23 of 113 | 0 of 62 |
| `MTLStorageModeManaged`, 2048 x 2048 | 66 of 73 | 0 of 23 |
| over an `MTLBuffer`, 1024 x 1024 | 30 of 44 | 0 of 100 |
| over an `MTLBuffer`, 2048 x 2048 | 6 of 8 | 0 of 17 |

The UHD 630 showed the same, the GTX 1650 with its own memory did not. Surfaces that programs share (`IOSurface`) were right, because the
locks of macOS wait for the library there, and so were shared textures.

- **Managed textures have two copies on every card now**, one of the program's and one of the card's, as they always had with NVIDIA.
  A new one costs the same as before. One of 1024 x 1024 and more that is filled again for each frame takes 1.5 to 3 ms longer on the Arc,
  as long as a shared one.
- **A texture over a buffer returns to the program once it is made**: 1.3 ms for a small one, 3 ms for 1024 x 1024. Before, that work
  was done behind the program's back. The message carries a flag that asks for the answer, and the library answers each one that has it,
  also when it refuses the texture. Two rules, one in macOS and one in Windows, are not enough here: when they differ, the program
  waits for ever.

### The window of macOS, keys and mouse

The window belongs to the graphics library. While it is active every key is for macOS, through a keyboard hook of SDL's that swallows
the keys of Windows' shell. Ctrl+Alt+Win gives them back until the window is active again. These things are ours:

- **Alt+Tab is Windows' own.** macOS switches its programs with the Windows key and Tab and has nothing on Alt+Tab, and a person who
  does not know Ctrl+Alt+Win was held in the window. Alt alone still never reaches Windows: Alt+Shift changes the keyboard language
  there, and types capital Polish letters in macOS. So a second hook, put in after SDL's and therefore asked first, waits for Tab with
  the left Alt down, sends Windows an Alt and a Tab of its own, and lets the person's Alt through as it goes up. Which key belongs to
  whom is decided in `switcher.rs`, which knows no Windows and has its own tests.
- **Full screen is Alt+Enter**, in the library beside its own Ctrl+Alt+Enter, and only with the left Alt: with the right one it stays
  Option+Return for macOS. The menu of the program posts the registered message `reims-vgpu.FullScreen` to the window, which does
  the same. In the window of a single program the helper sets `AXFullScreen`.
- **The mouse is held for games only.** A program that hides the cursor and reads the motion of the mouse gets it, and the pointer of
  Windows stands still meanwhile. macOS hides its cursor while it starts too, so the pointer was held for 18 seconds of each start
  **[measured]**. It shows the cursor for a fifth of a second in between, so having shown it once says nothing: the window now waits
  until macOS has shown it for three seconds in a row. After the change the pointer was free in 364 of 364 looks during a start,
  and a program that hides the cursor still gets the mouse.
- **macOS with Windows is a task of Windows** (`setup/AtLogon`), not an entry under `Run`: only a task starts a program with the rights
  that Hyper-V wants and without a question. It runs `start --in-background`, and the menu asks Windows whether it is there, so
  nothing else remembers it. The removal of the program takes it away. The task needs no delay: the services of Hyper-V run 2 s after
  Windows shows its login screen, before anybody can log in **[measured]**. A macOS that nobody uses there costs little: two minutes
  after its login its four processors took 2.1 % of one core together and our process 0.7 to 1.4 %, with 720 exits to the hypervisor
  a second **[measured on a Core Ultra 7 258V]**.
- **`WSMACOS_SETTINGS=<name>`** in the environment gives the program settings and a folder of the machine of its own, for tests beside a
  macOS that is in use.
- **`start --no-window` has a window, a hidden one.** It draws nothing before somebody presses "Show macOS". An installation has a
  cloaked window instead, because Windows makes the small live picture only from a window that is drawn. A program without a desktop,
  such as one started over SSH, has none.

### One program, many computers

Nothing is decided by a vendor's name. The program asks the machine and steps down when the answer is no:

| Part | First choice | Then |
|---|---|---|
| Graphics card | the best card with Vulkan 1.3 that can present; the user may name another (Machine > Graphics card) | the next card, then a plain message about its driver; when it is lost, macOS is turned off properly and started again in a new process |
| Films | NVDEC on NVIDIA, else Direct3D 11, per codec and size, on the card Vulkan runs on (by LUID) | the guest's processor |
| Picture of a film | drawn into the surface by the GPU | copied by the CPU |
| Processors | threads one step above the usual priority of Windows | the priority that Windows chooses |
| Sound | the default Windows output, followed when it changes | a silent clock, so that films still play, also when the sound service of Windows stops in the middle **[measured]** |
| Microphone | the default Windows input, followed when it changes | silence at the right speed **[measured]** |
| Cameras | those of Windows, as they come and go | none while Windows' privacy settings refuse them; they come as soon as these allow it, told by an event of the registry **[measured]** |
| Location | that of Windows, while Location Services are on in macOS | none while any of Windows' three switches for it is off; macOS then says that it does not know where it is **[measured]** |
| Memory of macOS | what the settings say | the whole gigabytes that leave Windows 3 GB free, 4 at least |
| Kind of that memory | in one go or pinned, as long as Windows can hold its size in place, pinned twice its size, and 2 GB more, 8 with a graphics card that has no memory of its own **[measured]** | page by page |

Which card that is, the window says before macOS is installed. The answer comes from the graphics library itself
(`rvg_gpus`, our export): the same check and the same choice as when macOS starts, not a second list of requirements that
could differ. It is asked in a process of its own, `WSmacOS.exe cards`, because the question loads the drivers: one that
fails, or that does not answer within 20 s, takes only that process along.

An AMD card and an AMD processor are two questions: the processor also needs kernel patches in the guest **[open]**.

## 2. Components

```
WSmacOS.exe  (C++23, one binary: GUI, CLI, background host)
 |- vmm      HCS: create, start, stop, save; UEFI + SCSI + NIC + COM + FlexibleIov
 |- gpu      HDV device: registers, 1 GiB region, doorbell pages, MSI-X; loads the GPU library
 |- net      downloads that go on where they stopped
 |- image    Apple's servers and signatures, installer package, FAT32 and raw disks; reads VHDX, APFS, HFS+ and DMG
 |- boot     prepares Apple's kernel with our kexts and patches for the start
 |- setup    installation and removal: identity, disks, the script for macOS, its progress; finds what macOS wants to start
 |- support  results, handles, texts, settings; log of every run, crash record, redactor
 |- guest    Apple's guest agent and virtio sockets: commands and terminals in macOS
 |- virtio   queues and transport of Apple's built-in virtio drivers
 |- audio    virtio sound devices, WASAPI output and input
 |- share    folders of Windows: virtiofs device, FUSE server
 |- apps     applications of macOS: list, icons, opening, installing, shortcuts
 |- bridges  clipboard, drive letter; display size **[open]**
 |- gui/cli  same framework, theme, languages and conventions as WSA-Next
        | VMBus + vPCI
macOS guest
 |- WSBoot.efi, our loader, for every start: macOS, Recovery, installation, updates
 |- Lilu, VirtualSMC, MacHyperVSupport (our fork: PCI bridge work, sockets, shared folders)
 |- GPU guest drivers (Graft, ReimsGraphics, RgfxGate)
 |- Apple's own guest agent: commands, shutdown, clock
```

**VM owner.** HCS, not the Hyper-V management service: HDV requires an HCS handle, the VM's life is tied to our
process, and HCS ships with the Virtual Machine Platform feature, so Windows Home is reachable. Whether UEFI plus
synthetic video works there without the full Hyper-V role is **[open]**.

**GPU.** The host side is `reims-vgpu` behind its C API, as a separately built and replaceable DLL
(GPL-2.0-or-later OR LGPL-3.0-or-later), so our own code keeps its own licence. The API accepts a device with no
guest memory map and no Shared pool **[documented]**, so guest RAM never has to be imported into Vulkan. That was
the hardest obstacle on Hyper-V. Our code replaces QEMU's `reims-graphics-pci`.

**Guest PCI bridge.** `HyperVPCIBridge` allocates BARs only below 4 GiB, and macOS places prefetchable BARs there
anyway, so the VM needs a low MMIO gap above 1 GiB (`LowMmioGapInMB`) **[documented]**. Protocol 1.1 is the only
version it offers, with one MSI per request; our fork adds newer protocols and multi-vector MSI-X as needed **[open]**.
The graphics device needs one vector only **[documented]**. Fixed in our fork so far: lost end-of-message on several
CPUs, framebuffer range reserved too small, bridge starting before the root has its address pool, MSI high address
shifted the wrong way, order of `ResourcesAssigned`, memory decoding kept on, serialized VMBus requests.

**Bootloader.** One, `WSBoot.efi` (`loader/`, 16,896 bytes, no library and no C runtime, only the declarations of
EDK II), for every start: macOS, Recovery, the installer and updates. Nothing else, not even Apple's `boot.efi`, runs
between Windows and Apple's kernel. A Hyper-V VM is always the same machine, so every decision can be made on Windows,
where it can be tested. The boot disk is made anew at every start.

- `image/VirtualDisk`, `image/AppleDisk`, `image/DiskImage`, `image/HfsVolume`: Windows reads the disk of the Mac itself,
  without mounting it: VHDX, APFS, Apple's disk images, HFS+. The kernel, 67 MB, takes 0.1 s **[measured]**. This is
  possible because every restart of macOS ends the machine of the Host Compute System, so between two runs nobody writes
  to the disk. After a power cut the last changes are still in the log of the VHDX; Windows puts them in their places
  first **[measured]**.
- `setup/Bootable`: what is to be started. The system: its kernel and the seal of its volume from the volume Preboot.
  Recovery: the kernel from inside `BaseSystem.dmg` on the volume Recovery. The installer and updates: the kernel and
  the arguments that Apple's own file `com.apple.Boot.plist` names beside the loader that they wanted to be started.
  With a "Root UUID" in it the kernel gets exactly that volume, the one with the data; without one it gets the volume
  group and the seal of the system, as at a usual start. An update of a running macOS puts its kernel only on that
  volume, the installer beside the loader too **[measured]**. The log says what every start was made for, and also
  when macOS asked for something that is not there.
  Apple has two loaders, `boot.efi` and `bootbase.efi`; the second one, for Recovery and the installer, sets two more
  flags in `boot_args`, by which System Integrity Protection opens nearly everything. We set them where Apple's file is
  the second one, and nowhere else. Without them `startosinstall` refuses every disk but its own **[measured]**.
- `src/boot` fits the kernel collection to Hyper-V, links our kexts into it and writes one file with the memory image of
  the kernel, its relocations, device tree, `boot_args`, SMBIOS and ACPI tables and the NVRAM values that Apple's
  drivers expect, in about 0.1 s **[measured]**. The kexts become one more segment of the collection. Compared link
  by link with what another linker makes of the same kexts: 415,690 links, 3 differences, and ours are right **[measured]**. `boot/KernelPatches` has the few
  places where the kernel expects real hardware, found by symbol and pattern.
- The loader reads the file, checks its sums, puts the kernel at a random address, fills in the addresses of this start,
  leaves the firmware and jumps: 0.13 s after power-on **[measured]**. For Recovery it reads the disk image into memory
  first, straight from the places on the Mac's disk that Windows found; the kernel mounts it from there.
- macOS says in the NVRAM what it wants next, and only the firmware can read that. When it is not what the file was made
  for, the loader writes a report into a fixed place of the boot disk (`boot/StartFile`, `Report`), takes the one-time
  requests back and restarts; Windows reads the report and prepares the other start. When the loader cannot go on, the
  report holds the reason and the user sees it.
- macOS writes that disk, and a program with the rights of an administrator reads it, so nothing on it is trusted: every
  place and length is checked, trees that lead in circles end, and the whole program is built with the range checks of
  the C++ library. 15,000 disks and 800 kernels with damage at random places, their checksums made right again, never
  led outside a buffer **[measured]**.
- `setup/BootDisk` keeps in `start.json` what the NVRAM said last. A start that stays silent for three minutes is broken
  off and tried again, up to three times in a row, so a hang needs nobody at the keyboard.

`WSmacOS.exe start --recovery` answers after 6.6 s **[measured]**, and the restart from Recovery is a usual start again.
macOS itself does not let anybody set Apple's variable `recovery-boot-mode`, not even root.

Three changes are in Apple's kexts rather than in the kernel. `AppleEFINVRAM` lists the firmware's variables with a
buffer of 4096 bytes for a name, and Hyper-V's firmware refuses more than 2048 after a few names, so macOS would see
no NVRAM at all. And `AppleSMC` sets a watchdog of the system
controller when the kernel panics. There is no such controller, so the driver panicked once more inside the panic, and
macOS kept all processors busy for ever. With the change, macOS writes its report
and answers again 9 s after a panic **[measured]**.

The third one keeps the user from being locked out. The password of FileVault is asked for by Apple's boot loader, long
before our graphics card and keyboard work: after FileVault was switched on the machine stayed black for ever
**[measured]**. `apfs` has a function that says whether FileVault is allowed.
It now says no for the volume with the user's data; macOS then refuses with an error and takes
its keys back, and other volumes can still be encrypted **[measured]**. The disk of the machine can be protected with
BitLocker in Windows. Real support is possible later: the kernel takes the key of the volume from the data of its boot
loader (`AppleFDEKeyStore::parseBootData`), so WSBoot could hand it over after Windows asked for the password.

### Network

An endpoint of the Host Compute Network on the "Default Switch", which gives addresses and DNS and follows whatever
connection Windows uses. Windows makes that switch together with Hyper-V's own tools; where it is missing, `vmm/Network`
makes a network of the same kind with a number of its own, which goes away when Windows restarts. HNS cannot make any
network while an adapter of another program claims every address (a prefix of 0 bits); the log and the error then name
that adapter.

**Speed.** Windows to macOS 870 to 1,340 MB/s, macOS to Windows 1,750 MB/s, and 960 to 990 MB/s when Windows reads from the drive of
macOS, on a Core Ultra 7 258V **[measured]**. It depends on the adapter that Windows has on the switch. With its offloads (LSO,
checksums, RSC) turned off the same computer got 205 to 240 MB/s: the switch then cuts what macOS sends into pieces of 1,460
bytes, one allocation each, in a single thread that has a core for itself (`SegLibCreateDuplicateNblsCopyData`), and macOS
spends 94 % of the time waiting for its acknowledgements. There a filter driver for capturing packets was bound to every adapter, and the
values went back to 0 whenever an adapter started anew; without it they stay. `Get-NetAdapterAdvancedProperty` shows them, and the
report for support says of each adapter whether it takes large sends.

**Windows can lock its network services for ever.** HNS starts the server for names of a network anew
(`ICSNetwork::ResetDhcpDns`) when a guest takes no address for a while. If a question for a name ends in that moment, one
thread of the service SharedAccess (`ipnathlp.dll`) waits in `NhDeleteSocket` for the end of a read and holds the lock that
the end of the read needs. HNS waits for that service with its own lock, and every program with a network of Hyper-V waits
for HNS, WSL as well. It happened here after a slow start of macOS, and our program hung in `HcnDeleteEndpoint`
**[measured, stacks of all three]**. So every call to HCN has a thread of its own and a limit. When the adapter of a new
machine is not there after 20 s, `vmm/Network` ends the process of SharedAccess, if no other service lives in it; Windows
starts it again. In the real case the network was back at once **[measured]**. If that does not help, macOS runs without a
network and the log says why.

### Connections that Hyper-V refuses

Every device of a machine has a channel, and each channel needs a connection in the hypervisor, whose number `vmbusr.sys`
takes from a list of free ones. On the Core Ultra 7 the number 12 was free in that list, and the hypervisor refused it each
time (`HvConnectPort`, 0xC0350012). The driver then gives the channel up without an answer to the machine. It hit a third
of the starts, always the channel that got this number: the microphone or the folders, for whose answer the bus driver in
macOS waited 30 s while the disk had to wait too, and once a device that the firmware of the machine needs, which then
stood still for two minutes **[measured, trace of vmbusr]**. Where the number was lost is not known.

Only the trace of the driver tells of it (`Microsoft.Windows.HyperV.VMBus`, errors only). `vmm/ChannelWatch` listens there
from the first machine on, and a machine with a refused connection is started again before macOS has written to its disk: it gets
other numbers. That takes 3 to 4 s **[measured]**. After six in a row macOS has to do without the device, and
the log advises to restart Windows.

### The drive letter while macOS logs in

`smbd` takes a connection long before it can answer: it asks `digest-service` first, which macOS runs with a low priority.
With two processors 126 threads want to run in the first minute after a login, and `digest-service` got 0.03 s of processor
time in 20 s **[measured]**. Windows gives a server 20 s for its first answer and then begins again. So `drive.sh` asks the first
question of SMB itself, and tells Windows the address when `smbd` has answered. macOS also writes the keys of the account anew
at the login, so a right password may be refused for a while; Windows' side tries for five minutes.

### Sleep of Windows

`vmm/HostSleep` pauses the machine when Windows announces its sleep (`PBT_APMSUSPEND`) and lets it go on afterwards. Its
clocks stand still meanwhile, so no command of the kernel counts as hung. Pausing takes no measurable time and going on 16 ms,
with all our devices attached **[measured]**. The time of the day is late by the length of the sleep then; Apple's guest
agent sets it through `date` in the same second. In a real sleep of 80 s on the Core Ultra 7, with Modern Standby, the network
and the drive letter were there again at once **[measured]**. So were they on the i7-9750H after 46 minutes, in which Windows
had gone from sleep into hibernation: the memory of the machine went to the disk and came back **[measured]**.

### Logs, for computers that are not here

This program runs on processors and graphics cards that we do not own, so what a user sends has to be enough.

- `support/Journal` writes one file for each run (`%LOCALAPPDATA%\WSmacOS\Logs`): first the facts about the computer that
  decide (`vmm/Computer`: Windows, processor and its features, memory, cards and drivers), then everything the program says
  and what the graphics library writes. A crash leaves its address and stack there. 20 files or 16 MB stay, and the
  last three runs that ended badly stay longer; what the library may write into one of them ends at 4 MB.
- `app/Report` packs them into one ZIP, from the window or with `WSmacOS.exe report`, together with the state of the parts of
  Windows we need and, when macOS runs, its kernel log, panics and drivers. It is a local file; nothing is sent.
  Serial numbers, network addresses and the names of the user and the computer are taken out first (`support/Redactor`), and the
  numbers of this Mac wherever they stand.
- Before the logs are read, the report asks the running program twice, five seconds apart, for the counters of the graphics
  library (`Report::Pace`, two events, no window needed). The library then writes one line about that time: pictures per
  second, the time of the card for each, how busy the card was and our threads. So a report made while the picture
  stutters says whether the card, macOS or our side holds it back.
- A panic of the macOS kernel is there with its whole text. macOS itself keeps less than 9 KB of it in the NVRAM and cuts
  off the reason. Our MacHyperVSupport tells Hyper-V where the text is (`IOPlatformPanicAction` and the crash registers of
  the hypervisor), WSmacOS reads it out of the memory of the machine (`vmm/Panic`), and the machine starts again
  2 s after the panic, not after 9 **[measured]**.
- A start has no fixed time limit. It is given up when macOS says nothing for three minutes **and** reads nothing from its
  disk (`vmm/DiskActivity`), so a slow computer is not mistaken for one that hangs.

### Setup and removal

`build_msi.ps1` makes the MSI with what Windows has (`makecab` and the COM objects of Windows Installer), with every
language in one package. Its custom actions are commands of the program itself (`app/SetupActions`):

- Before files are replaced or removed, every window is closed and a running macOS is turned off properly, as the user at
  the desktop. When macOS stays on, or is being installed, Setup ends with that message and has changed nothing.
- `MSIRESTARTMANAGERCONTROL=DisableShutdown`. With `Disable`, Windows Installer falls back to its old search for files in
  use, which takes 65 s; now a removal takes 3 s **[measured]**.
- Whoever removes the program is asked whether macOS goes too; a silent removal keeps it, unless `REMOVEDATA=1` says so.
- `setup/Removal` deletes only what the program put into the folder of the machine, never the folder with anything else in
  it. The same is behind "Remove macOS" in the window and `WSmacOS.exe uninstall`.

## 3. What is reused from WSA-Next

`support` (Result, Handle, Json, Sha256, Signature, Text/.lng, Settings, HostEvents), `net/Downloader`, the GUI
framework (Theme, Widgets, Menus, Dialogs), tray and single-instance host, evidence-based `build.ps1`, MSI builder,
signed release catalog. Copied, not linked, so both projects stay standalone.

## 4. Roadmap, each step with its proof

| Step | Done when |
|---|---|
| **M0** Feasibility | own PCI device on HCS **[measured]**; Tahoe recovery boots on Hyper-V on this machine **[measured]** |
| **M1** Tahoe installed | unattended disk preparation, install, desktop on the synthetic framebuffer; reboot and shutdown clean |
| **M2** HCS host | the same disk boots from `WSmacOS.exe` with no Hyper-V Manager VM |
| **M3** Metal | the GPU device drives the desktop on Intel Arc 140V **and** NVIDIA GTX 1650; no handle or VRAM growth |
| **M4** Installer | GUI and CLI: install, start, stop, shell, verify, uninstall; 21 languages |
| **M5** Bridges | clipboard, folders, audio, dynamic resolution, sleep and resume |
| **M6** Release candidate | clean-machine install, Windows 10 and Home checks, signed MSI, documentation |

## 5. Hard limits, stated up front

- Apple's licence allows macOS in a VM only on Apple hardware. We ship no Apple file: the user's own machine
  downloads the recovery image from Apple. The README has to say both things plainly.
- Tahoe 26 is the last release Apple supports on Intel Macs.
- No DRM video, and no promise about iCloud, iMessage or the App Store. No workaround for attestation.
- Identifiers are generated per installation, locally, and never committed.

## 6. Engineering rules

Same as WSA-Next: `/W4 /WX`, `Result<T>`, events instead of polling, every string in `en.rc` + `pl.lng`, toolchain
found by evidence, GPU changes accepted only after both Intel and NVIDIA tests.

One statement does one thing: no comma operator that hides a second one (`return Close(x), false;`), no argument that changes the
state it is computed from. A line of code has at most 160 characters. A reader and a debugger then see one step at a time.

The program is one executable for window and command line. It belongs to the console subsystem, so a shell waits for it and
gets its output and exit code; the manifest asks for `consoleAllocationPolicy` = `detached` (Windows 11 24H2), so no console
flashes up behind the window when Explorer starts it. Older versions of Windows ignore that and the program lets the
console go by itself. Started by a double click with a command, it waits for a key at the end, unless its window is hidden:
nobody could press one there.
