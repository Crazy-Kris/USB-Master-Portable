// Unit tests for the command/script builders in src/logic.h.
// Build & run anywhere:  g++ -std=c++17 -I src tests/test_logic.cpp -o test && ./test
#include <cassert>
#include <iostream>
#include <string>

#include "logic.h"

using namespace usbmaster;

static bool Contains(const std::string& hay, const std::string& needle) {
    return hay.find(needle) != std::string::npos;
}

int main() {
    // Drive-letter safety: C: and non-letters refused.
    assert(IsSafeDriveLetter('E'));
    assert(IsSafeDriveLetter('e'));
    assert(!IsSafeDriveLetter('C'));
    assert(!IsSafeDriveLetter('c'));
    assert(!IsSafeDriveLetter('1'));
    assert(!IsSafeDriveLetter(':'));

    // Labels cannot break out of a command line.
    assert(IsValidLabel("USB"));
    assert(IsValidLabel("MY STICK-1"));
    assert(!IsValidLabel(""));
    assert(!IsValidLabel("TOOLONGlabel1"));
    assert(!IsValidLabel("a;b"));
    assert(!IsValidLabel("a'b"));
    assert(!IsValidLabel("a\"b"));
    assert(!IsValidLabel("a|b"));
    assert(!IsValidLabel(" lead"));

    assert(IsValidFileSystem("FAT32"));
    assert(IsValidFileSystem("exFAT"));
    assert(IsValidFileSystem("NTFS"));
    assert(!IsValidFileSystem("ext4; rm"));

    assert(IsValidSplitSizeMB(100));
    assert(!IsValidSplitSizeMB(99));
    assert(!IsValidSplitSizeMB(0));
    assert(!IsValidSplitSizeMB(-5));

    // Commands target exactly the chosen drive.
    assert(BuildChkdskScanCommand('e') == "chkdsk E:");
    assert(BuildChkdskRepairCommand('F') == "chkdsk F: /f /r /x");
    assert(BuildDirtyQueryCommand('G') == "fsutil dirty query G:");
    std::string fmt = BuildFormatCommand('E', "exFAT", "USB", true);
    assert(Contains(fmt, "format E: /FS:exFAT /V:USB /X /Q"));
    std::string fmtFull = BuildFormatCommand('E', "NTFS", "DATA", false);
    assert(Contains(fmtFull, "format E: /FS:NTFS /V:DATA /X"));
    assert(!Contains(fmtFull, "/Q"));

    // Every destructive PowerShell script re-checks the disk is USB and
    // non-system before acting.
    std::string split = BuildSplitScript('E', 2, 1024, "exFAT", "USB2");
    assert(Contains(split, "Get-Disk -Number 2"));
    assert(Contains(split, "BusType -ne 'USB'"));
    assert(Contains(split, "IsBoot"));
    assert(Contains(split, "Resize-Partition -DriveLetter 'E'"));
    assert(Contains(split, "1024MB"));
    assert(Contains(split, "New-Partition -DiskNumber 2"));
    assert(Contains(split, "Format-Volume"));
    assert(Contains(split, "'USB2'"));

    std::string combineSafe = BuildCombineScript('E', 2, 0);
    assert(Contains(combineSafe, "BusType -ne 'USB'"));
    assert(!Contains(combineSafe, "Remove-Partition"));
    assert(Contains(combineSafe, "Resize-Partition"));

    std::string combineDelete = BuildCombineScript('E', 2, 1);
    assert(Contains(combineDelete, "Remove-Partition -DiskNumber 2"));
    assert(Contains(combineDelete, "DriveLetter -ne 'E'"));

    std::string rebuild = BuildRebuildScript(3, "FAT32", "USB", true);
    assert(Contains(rebuild, "Clear-Disk -Number 3 -RemoveData -RemoveOEM"));
    assert(Contains(rebuild, "BusType -ne 'USB'"));
    assert(Contains(rebuild, "Initialize-Disk"));
    assert(!Contains(rebuild, "-Full"));
    std::string rebuildFull = BuildRebuildScript(3, "FAT32", "USB", false);
    assert(Contains(rebuildFull, "-Full"));

    std::string health = BuildHealthInfoScript('E', 2);
    assert(Contains(health, "Get-Volume -DriveLetter 'E'"));
    assert(Contains(health, "HealthStatus"));

    // EncodedCommand round-trip shape: base64 of UTF-16LE.
    // "AB" -> bytes 41 00 42 00 -> "QQBCAA=="
    assert(Base64EncodeUtf16("AB") == "QQBCAA==");
    assert(Base64EncodeUtf16("") == "");
    std::string ps = BuildPowerShellCommand("Write-Output 1");
    assert(Contains(ps, "powershell.exe -NoProfile"));
    assert(Contains(ps, "-EncodedCommand "));

    std::cout << "All USB Master logic tests passed.\n";
    return 0;
}
