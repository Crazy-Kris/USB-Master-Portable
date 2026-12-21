![USB Master Portable](banner.png)

# USB Master Portable

**Version 0.1** — a portable Windows tool for checking, repairing,
formatting and repartitioning USB sticks.

**Version 0.1** — USB stick တွေကို စစ်ဆေး၊ ပြုပြင်၊ format လုပ်၊
partition ခွဲ/ပေါင်း လုပ်နိုင်တဲ့ portable Windows tool ဖြစ်ပါတယ်။

One single `.exe`. No installation, no setup, no internet needed.
Copy `USB Master.exe` anywhere — Desktop, a folder, even another USB
stick — and double-click it. It asks for administrator permission because
formatting and partition work require it.

`.exe` တစ်ခုတည်းပါ။ Install လုပ်စရာ မလိုပါဘူး၊ internet လည်း မလိုပါဘူး။
`USB Master.exe` ကို ကြိုက်တဲ့နေရာ ကူးထားပြီး double-click ဖွင့်ရုံပါပဲ။
Format / partition အလုပ်တွေအတွက် administrator permission တောင်းပါမယ်။

---

## What is it for? / ဘာအတွက်သုံးလို့ရလဲ

USB sticks fail in annoying ways: Windows says *"You need to format the
disk before you can use it"*, files copy with errors, capacity shows the
wrong size, the stick turns RAW, or you simply want to split one stick
into two drives or merge partitions back into one. USB Master puts the
fixes for all of these in one small window, using only tools that are
already built into Windows (`chkdsk`, `format`, `fsutil`, and PowerShell
Storage cmdlets).

USB stick တွေမှာ ဒီလိုပြဿနာတွေ ဖြစ်တတ်ပါတယ် — *"You need to format the
disk before you can use it"* လို့ ပေါ်တာ၊ file ကူးရင် error တက်တာ၊
capacity မှားပြတာ၊ stick က RAW ဖြစ်သွားတာ၊ ဒါမှမဟုတ် stick တစ်ခုကို
drive နှစ်ခု ခွဲချင်တာ / partition တွေ ပြန်ပေါင်းချင်တာမျိုးပါ။
USB Master က ဒါတွေအားလုံးရဲ့ အဖြေကို window တစ်ခုတည်းမှာ စုထားပေးပြီး
Windows ထဲမှာ ပါပြီးသား tool တွေ (`chkdsk`, `format`, `fsutil`,
PowerShell Storage cmdlets) ကိုပဲ သုံးပါတယ်။

### Good for repairing / ပြုပြင်ဖို့ ကောင်းတဲ့ အခြေအနေများ

| Problem / ပြဿနာ | Use / သုံးရန် |
|---|---|
| Stick feels slow, files corrupt, copy errors | Health Check → Fix Bad Sectors |
| "Scan and fix" / dirty volume warnings | Health Check, then Fix Bad Sectors |
| Bad sectors reported by Windows | Fix Bad Sectors (`chkdsk /f /r`) |
| Stick shows RAW or "format before use" | Force Format with **Rebuild whole stick** |
| Wrong capacity (e.g. 64 GB stick shows 8 GB) | Force Format with **Rebuild whole stick** |
| Corrupt partition table, unallocated mess | Force Format with **Rebuild whole stick** |
| Want two drives on one stick (e.g. boot + data) | Split Partition |
| Want one big drive again | Combine / Extend |
| Checking a second-hand / suspicious stick | Health Check (includes surface scan) |
| Safe removal without data loss | Eject Safely |

> ⚠️ If Surface Scan finds many unreadable areas and Fix Bad Sectors
> cannot repair them, the stick's memory is physically failing. Back up
> what you can and replace the stick — no software can fix dead flash.
>
> ⚠️ Surface Scan မှာ ဖတ်မရတဲ့နေရာ အများကြီးတွေ့ပြီး Fix Bad Sectors
> နဲ့လည်း မပြင်နိုင်ရင် stick ရဲ့ memory က physical ပျက်နေတာပါ။
> ရသလောက် backup လုပ်ပြီး stick အသစ် လဲပါ — ပျက်နေတဲ့ flash ကို
> software နဲ့ ပြင်လို့ မရပါဘူး။

---

## Features / လုပ်ဆောင်ချက်များ

### 1. Health Check (includes Surface Scan)
One complete check in a single click:

1. **Fast checks** — volume/disk health status, capacity, free space,
   file system, dirty-bit check, and a read-only `chkdsk` scan.
2. **Surface scan (read-only)** — reads the **entire** stick from start
   to finish and reports unreadable (bad) areas, with progress in the
   status bar. This checks the physical memory, not just the file
   system — useful for suspect sticks and fake-capacity checks.

Changes nothing and never writes to the stick — safe to run any time.
The surface scan can take a while on large sticks (roughly 20–60
minutes for 64 GB, depending on stick speed) and can be cancelled.

တစ်ချက်နှိပ်ရုံနဲ့ အပြည့်အစုံ စစ်ပေးပါတယ် —

1. **Fast checks** — volume/disk health, capacity, free space, file
   system, dirty-bit စစ်ပြီး read-only `chkdsk` scan လုပ်ပါတယ်။
2. **Surface scan (read-only)** — stick **တစ်ခုလုံး**ကို အစကနေ
   အဆုံးထိ ဖတ်ပြီး ဖတ်မရတဲ့ (bad) နေရာတွေ ပြပေးပါတယ်။ Physical
   memory ကိုပါ စစ်တာမို့ သံသယရှိတဲ့ stick တွေနဲ့ capacity အတု
   စစ်ဖို့ ကောင်းပါတယ်။

ဘာမှ မပြောင်းလဲဘဲ stick ထဲ မရေးတဲ့အတွက် လုံခြုံပါတယ်။ Stick ကြီးရင်
ကြာနိုင်ပါတယ် (64 GB ဆို မိနစ် ၂၀–၆၀ ခန့်)၊ Cancel နဲ့ ရပ်လို့ရပါတယ်။

### 2. Fix Bad Sectors
Runs `chkdsk /f /r /x`: repairs file-system errors, locates bad sectors
and recovers readable data. The volume is dismounted first, so close
files on the stick before starting. Back up important files first.

`chkdsk /f /r /x` run ပေးပါတယ် — file-system error ပြင်တယ်၊ bad sector
ရှာပြီး ဖတ်ရတဲ့ data ကို recover လုပ်ပါတယ်။ Volume ကို အရင် dismount
လုပ်တဲ့အတွက် stick ပေါ်က file တွေ ပိတ်ထားပါ။ အရေးကြီး file တွေ
အရင် backup လုပ်ပါ။

### 3. Force Format
Formats the selected volume as **FAT32, exFAT or NTFS** with your choice
of label and quick/full format. `/X` forces the volume to dismount so
open handles don't block the format.

ရွေးထားတဲ့ volume ကို **FAT32 / exFAT / NTFS** နဲ့ label ကိုယ်တိုင်ပေး၊
quick/full ရွေးပြီး format လုပ်ပေးပါတယ်။

**Rebuild whole stick** (checkbox): erases the stick's partition table
and creates one fresh partition using all space. This is the fix for
RAW sticks, wrong capacity, and corrupt partition tables.

**Rebuild whole stick** (checkbox): stick ရဲ့ partition table ကို
ဖျက်ပြီး space အကုန်သုံးတဲ့ partition အသစ် တစ်ခု ဖန်တီးပေးပါတယ်။
RAW ဖြစ်နေတဲ့ stick၊ capacity မှားပြတဲ့ stick၊ partition table
ပျက်နေတဲ့ stick တွေအတွက် အဖြေပါ။

### 4. Split Partition
Shrinks the selected partition by the size you enter (MB) and creates a
new formatted partition in the freed space, with its own drive letter.
Existing files stay on the first partition. Shrinking can fail if files
cannot be moved — free up space or defragment first if it does.

ထည့်ထားတဲ့ size (MB) အတိုင်း partition ကို ကျုံ့ပြီး လွတ်လာတဲ့နေရာမှာ
drive letter သီးခြားနဲ့ partition အသစ် ဖန်တီးပေးပါတယ်။ ရှိပြီးသား
file တွေက ပထမ partition မှာပဲ ကျန်ပါတယ်။

### 5. Combine / Extend
Click **Combine / Extend** and a dialog asks which mode to use
(it no longer takes space on the main window):

- **Extend into unallocated space only (safe)** — grows the partition
  into adjacent free space. Nothing is deleted.
- **Delete other partitions, then extend** — removes every other
  partition on the stick (their data is lost) and extends this one as
  far as possible.

Mode နှစ်ခု ရှိပါတယ် — unallocated space ထဲကိုပဲ extend လုပ်တာ
(လုံခြုံ) နဲ့၊ တခြား partition တွေဖျက်ပြီးမှ extend လုပ်တာ
(အဲဒီ data တွေ ပျက်ပါမယ်) ပါ။

### 6. Eject Safely
Flushes and ejects the stick so you can unplug it without corrupting
files.

File မပျက်အောင် stick ကို flush လုပ်ပြီး eject လုပ်ပေးပါတယ်။

---

## Safety / လုံခြုံရေး

- Only removable (USB) drives are listed by default, and **C: is always
  refused**. ("Show fixed drives too" exists for USB hard drives that
  report as fixed — use it carefully.)
- Format / split / combine / repair ask you to **type the drive letter**
  before anything happens.
- Before any partition or rebuild operation, the app re-checks on the
  Windows side that the target disk really is a USB, non-system disk.
  If the drive letter moved to another disk, it aborts.
- ⚠️ **Format, split, combine and rebuild erase data.** Back up
  important files first. There is no undo.

- USB (removable) drive တွေပဲ ပြပေးပြီး **C: ကို လုံးဝ လက်မခံပါဘူး**။
- Format / split / combine / repair မလုပ်ခင် **drive letter ကို
  ကိုယ်တိုင် ရိုက်ထည့်ပြီး** အတည်ပြုရပါတယ်။
- Partition / rebuild အလုပ်မစခင် target disk က USB disk အစစ်
  ဖြစ်ကြောင်း Windows ဘက်ကနေ ထပ်စစ်ပါတယ်။
- ⚠️ **Format, split, combine, rebuild က data ဖျက်ပါတယ်။**
  အရေးကြီး file တွေ အရင် backup လုပ်ပါ။ Undo မရှိပါဘူး။

## Requirements / လိုအပ်ချက်

- Windows 10 / 11 (64-bit). Windows 8.1 also works if the Universal
  CRT update (KB2999226) is installed.
- Administrator rights (the app asks automatically).
- No internet, no installation, no extra runtimes.

## How to use / အသုံးပြုနည်း

1. Plug in the USB stick and run `USB Master.exe` (approve the
   administrator prompt).
2. Select the stick in the list. Check the letter, label and capacity
   match the stick you mean.
3. Start with **Health Check**. If it reports problems, try
   **Fix Bad Sectors**. If the stick is RAW or the wrong size, use
   **Force Format** with **Rebuild whole stick**.
4. Read the log at the bottom — every action reports what it did.
5. Use **Eject Safely** before unplugging.

1. Stick တပ်ပြီး `USB Master.exe` ဖွင့်ပါ (administrator prompt ကို
   approve လုပ်ပါ)။
2. List ထဲက stick ကို ရွေးပြီး letter / label / capacity မှန်မမှန်
   စစ်ပါ။
3. **Health Check** ကနေ စပါ။ ပြဿနာတွေ့ရင် **Fix Bad Sectors**၊
   RAW ဖြစ်နေရင် ဒါမှမဟုတ် size မှားနေရင် **Force Format** +
   **Rebuild whole stick** သုံးပါ။
4. အောက်က log ကို ဖတ်ပါ — လုပ်ဆောင်ချက်တိုင်း report ပြပါတယ်။
5. မဖြုတ်ခင် **Eject Safely** သုံးပါ။

## Build from source

With MinGW-w64 (also used to build the released exe, from Linux or
Windows):

```sh
x86_64-w64-mingw32-windres src/app.rc -O coff -o src/app.res
x86_64-w64-mingw32-g++ -std=c++17 -O2 -municode -mwindows -static \
  src/main.cpp src/app.res -o "USB Master.exe" \
  -lcomctl32 -lgdi32 -luser32 -lkernel32 -ladvapi32 -lshell32 -luxtheme -ldwmapi
```

Or run `build.bat` on Windows if MinGW-w64 is in your PATH.
Logic tests: `g++ -std=c++17 -I src tests/test_logic.cpp -o test && ./test`

## Changelog

- **v0.1** — first release.

## License

MIT — see `LICENSE`.
