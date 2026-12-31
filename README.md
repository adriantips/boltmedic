# BoltMedic

Your program hits a fatal bug at 3 AM. BoltMedic brings it back from a moment before, finds a fix, patches it while it runs, and leaves you a pull request.

**Try it: [ward-bjsyk.sprites.app](https://ward-bjsyk.sprites.app)**, and type `storm`. Or watch [a minute of it](https://cdn.jsdelivr.net/gh/adriantips/boltmedic@main/docs/demo.mp4). Or [boot it on your own PC](#on-a-real-pc).

![eight programs crashing and coming back](docs/storm.png)

**This is a real operating system, not a web page that looks like one.** There's no Linux under it. It boots from a 2 MB disk image with its own kernel. The page streams the screen of one that's running in QEMU on a Sprite, and every visitor gets their own.

And this is my PC, started from a USB stick. All eight programs just crashed and came back. The surgeon on Fly has healed Santa already and is busy with the other seven. [The video](https://cdn.jsdelivr.net/gh/adriantips/boltmedic@main/docs/real-pc.mp4) has the rest: a second storm and another go at Santa, and nobody even crashes.

<a href="https://cdn.jsdelivr.net/gh/adriantips/boltmedic@main/docs/real-pc.mp4"><img src="docs/real-pc.jpg" width="560" alt="BoltMedic on a real monitor: eight crashes, each back after 21 microseconds, Santa healed after a second"></a>

BoltMedic was written during Hack-mas. It stands on two older things of mine, both in `vendor/`: [boltkernel](https://github.com/adriantips/boltkernel), my small kernel, and for real PCs the network drivers from my other OS ([more on that](#what-was-here-before-hack-mas)).

It treats programs as patients. When one crashes, a copy from just before takes its place, with its memory intact, and everyone else's requests carry on. Meanwhile an agent on a Fly Sprite reads the chart and writes a fix. Plain code puts that fix through 2,000 broken requests. If it survives, it goes into the living program, and whoever sent the deadly request gets a real answer.

Try `kill santa`. Santa keeps his list in memory, so ask him afterwards whether he forgot anyone.

## What happens in a crash

1. Before every request the kernel clones the program, copy on write. That's its spare life.
2. The request kills it. The spare takes over, the body is kept, and the request waits.
3. The surgeon gets the registers, the backtrace, the source and the request. It can read the body's memory and disassemble it.
4. It proposes an edit. The ward compiles it, keeps only the functions that changed, and links them against the addresses of the program that's already running.
5. The trials, in throwaway clones: the deadly request has to get an answer. Earlier good requests have to get exactly the same answers as before. 2,000 mutated requests must not crash it, hang it or leak raw memory into an answer.
6. The new code is mapped in and the old functions get a jump on their doorstep. Nothing restarts, ever.

The model never decides what goes live. The kernel does, in [`medic/cases.c`](medic/cases.c).

## Two Sprites, on purpose

A connector trusts the whole Sprite it's given to. You can paste your own C into BoltMedic, so your code and our GitHub access can't live together.

| | runs | connectors | internet |
|---|---|---|---|
| **ward** | the machines, the compiler, the web page | none | blocked |
| **brain** | the surgeon | OpenRouter, GitHub | yes |

There's a fuse too. Fly's free credit is $5 a month, so the ward adds up what being awake costs and closes for the day at 40 cents.

The two Sprites only meet through two service grants: the ward may ring the surgeon's bell, and the surgeon may call the operating theatre. The bell also wakes the surgeon up. Nobody around, nobody awake.

Pull requests are only for [our own patients](https://github.com/adriantips/boltmedic/pulls), one per bug, never for a visitor's code. Please don't merge them, the patients need their bugs.

## What was here before Hack-mas

[boltkernel](https://github.com/adriantips/boltkernel), my kernel, public since December 9. It's in `vendor/`, pinned and unchanged, and used like a library: booting, interrupts, memory, keyboard. The build only sets its boot menu to zero seconds, and for real PCs opens up three of its clock variables.

The image for real PCs also borrows network drivers, USB, Wi-Fi and TLS from ThunderOS and BoltOS, my other operating systems. All of that is older than the event too, and I added it on December 29, after sending in my entry. [`vendor/thunder/README.md`](vendor/thunder/README.md) says what changed. The machines on the web page don't have any of it.

Everything else was written during Hack-mas: the medic, the patients, the ward, the surgeon, the UEFI loader, and the small network stack that calls the ward.

## Numbers

Measured in QEMU without hardware acceleration, on a Mac, unless it says my PC.

- The kernel is 215 KB, with eight programs and their known fixes inside.
- Cloning a program takes 71 µs. Taking over after a crash takes 72 µs. That's the average over 8,000 deaths, with no page lost.
- On my PC the takeover took 21 µs, for each of the eight in the photo.
- It boots in about 65 ms, then shows off for four seconds.

And on Fly, with real models through the OpenRouter connector:

- `test/exam.py` has twelve bugs, all written by me. DeepSeek V4.1 Flash healed all twelve, three runs in a row, in 1.2 to 8.6 seconds each. One whole run costs less than a cent.
- The free models that step in behind it (Nemotron 3.5 Super VL goes first) healed eleven. Most took 5 to 15 seconds, the hard ones about a minute.
- The free models had nine bad fixes thrown out, DeepSeek one. Three leaked raw memory into an answer, two didn't compile, and five still crashed.

It may spend 15 cents a day. When that's gone the free models take over, 50 calls a day. When those are gone too, the surgeon reaches for its notes: fixes of its own that already survived the trials, for exactly this bug in exactly this source. They go through the trials again anyway, and the screen says "from its notes".

## Run it

You need clang, lld, llvm, nasm, python3 and qemu-system-x86_64.

```bash
./build.sh
qemu-system-x86_64 -drive file=build/boltmedic.img,format=raw
```

That's the medic alone. With nobody on the line it uses the fixes it already knows, and says so. For everything, with stand-ins for the model and GitHub:

```bash
python3 test/whole.py play
```

## On a real PC

[Download `boltmedic-pc.img`](https://github.com/adriantips/boltmedic/releases/latest) and write it to a USB stick with [balenaEtcher](https://etcher.balena.io) or `dd`. That erases the stick. Then turn Secure Boot off and pick the stick in your PC's boot menu. It starts on UEFI and on old BIOS PCs, runs from memory, and doesn't touch your disks.

With a cable in, it gets on the network by itself and calls the same surgeon as the web page, over TLS 1.3. For Wi-Fi, type `wifi`, then `wifi` and a number. `net` shows how it's going. Your Wi-Fi password stays in memory until you turn the PC off. A PC with no network still heals, with the fixes it already knows.

It has drivers for a lot of wired cards from the late nineties on, USB network sticks, and Wi-Fi from Intel, Atheros and Realtek. I tried 69 of them, but in an emulator, many as pretend chips I wrote myself, so yours may still surprise me. Wi-Fi with a password only met one made-up access point so far.

The only real PC so far is mine. It reached the surgeon, and all eight were healed with the first fix, 1.0 to 3.1 seconds after the crash.

https://github.com/user-attachments/assets/b36d5025-90d5-4558-986b-41ae439c985e

The ward doesn't take a PC's word for anything, so fixes made there never become new pull requests.

`./build.sh pc` builds that image.

## Tests

`test/boot.py` boots it six ways, `test/kernel.py` tries to break the kernel, `test/whole.py` runs every patient through the whole thing, `test/pc.py` does that for a PC that calls in, `test/cards.py` does it once per network card, and `test/exam.py` gives a real model twelve bugs. `deploy/deploy.sh` sets up both Sprites.

## Where things are

- `medic/` the kernel side: clones, crashes, trials, patching, the screen
- `patients/` eight small servers, one fatal bug each
- `ward/` the web page, the machines and the live linker
- `brain/` the surgeon, and the rules it can't argue with
- `pc/` the UEFI loader and the image for real PCs
- `vendor/` what I had before

## What it can't do

Programs have to take requests one at a time through a small runtime, because that's what makes a clean moment to go back to. A fix can't change the shape of data that's already in memory. And passing the trials means a fix survived everything we threw at it, which isn't the same as being right. That's what the pull request is for.
