// USB Master - pure command/script builders.
// Kept free of Windows headers so the safety-critical string building can be
// unit-tested on any platform (see tests/test_logic.cpp).
#pragma once

#include <cctype>
#include <string>

namespace usbmaster {

// A drive letter we are willing to operate on: a single A-Z letter.
// C: is refused outright - it is virtually always the Windows system drive,
// and no USB stick tool should ever format or repartition it.
inline bool IsSafeDriveLetter(char letter) {
    char up = static_cast<char>(std::toupper(static_cast<unsigned char>(letter)));
    return up >= 'A' && up <= 'Z' && up != 'C';
}

inline char UpperLetter(char letter) {
    return static_cast<char>(std::toupper(static_cast<unsigned char>(letter)));
}

// Volume labels: keep to a conservative ASCII set so a label can never break
// out of a command line or a PowerShell string. FAT32 allows 11 chars,
// exFAT/NTFS allow 32; we cap at 11 so every filesystem accepts it.
inline bool IsValidLabel(const std::string& label) {
    if (label.empty() || label.size() > 11) return false;
    for (char c : label) {
        bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                  (c >= '0' && c <= '9') || c == '_' || c == '-' || c == ' ';
        if (!ok) return false;
    }
    return label.front() != ' ' && label.back() != ' ';
}

inline bool IsValidFileSystem(const std::string& fs) {
    return fs == "FAT32" || fs == "exFAT" || fs == "NTFS";
}

// Split size for the new partition, in MB. At least 100 MB so Windows will
// happily create/format it; the upper bound is checked against the real
// volume at runtime (and again inside the PowerShell script).
inline bool IsValidSplitSizeMB(long long mb) {
    return mb >= 100 && mb <= 16LL * 1024 * 1024;  // <= 16 TB
}

inline std::string DriveSpec(char letter) {
    return std::string(1, UpperLetter(letter)) + ":";
}

// --- Read-only / repair commands -------------------------------------------

inline std::string BuildDirtyQueryCommand(char letter) {
    return "fsutil dirty query " + DriveSpec(letter);
}

// Read-only chkdsk scan (no /f): reports problems, changes nothing.
inline std::string BuildChkdskScanCommand(char letter) {
    return "chkdsk " + DriveSpec(letter);
}

// Bad-sector repair: /f fixes filesystem errors, /r locates bad sectors and
// recovers readable data, /x forces the volume to dismount first.
inline std::string BuildChkdskRepairCommand(char letter) {
    return "chkdsk " + DriveSpec(letter) + " /f /r /x";
}

// --- Force format ------------------------------------------------------------

// Plain format of the existing volume. "echo Y|" answers the
// "insert new disk" prompt; /X dismounts the volume first so open handles
// do not block the format ("force").
inline std::string BuildFormatCommand(char letter, const std::string& fs,
                                      const std::string& label, bool quick) {
    std::string cmd = "cmd.exe /c echo Y|format " + DriveSpec(letter) +
                      " /FS:" + fs + " /V:" + label + " /X";
    if (quick) cmd += " /Q";
    return cmd;
}

// --- PowerShell scripts ------------------------------------------------------
// Every destructive script re-checks, on the Windows side, that the target
// disk really is a USB disk before touching it. If the drive letter was
// reassigned between the click and the run, the script aborts instead of
// wiping the wrong disk.

inline std::string PsHeader() {
    return "$ErrorActionPreference='Stop';"
           "[Console]::OutputEncoding=[System.Text.Encoding]::UTF8;";
}

inline std::string PsUsbGuard(int diskNumber) {
    return "$d=Get-Disk -Number " + std::to_string(diskNumber) + ";"
           "if($null -eq $d){throw 'Disk not found.'};"
           "if($d.BusType -ne 'USB'){throw ('Refusing: disk '+" +
           std::to_string(diskNumber) +
           "+' is not a USB disk (BusType='+$d.BusType+').')};"
           "if($d.IsBoot -or $d.IsSystem){throw 'Refusing: boot/system disk.'};";
}

inline std::string BuildHealthInfoScript(char letter, int diskNumber) {
    std::string s = PsHeader();
    s += "$v=Get-Volume -DriveLetter '" + std::string(1, UpperLetter(letter)) +
         "' -ErrorAction SilentlyContinue;"
         "if($v){Write-Output ('Volume: '+$v.DriveLetter+':  Label='+$v.FileSystemLabel+"
         "'  FS='+$v.FileSystem+'  Health='+$v.HealthStatus+"
         "'  SizeGB='+[math]::Round($v.Size/1GB,2)+"
         "'  FreeGB='+[math]::Round($v.SizeRemaining/1GB,2))};";
    if (diskNumber >= 0) {
        s += "$d=Get-Disk -Number " + std::to_string(diskNumber) +
             " -ErrorAction SilentlyContinue;"
             "if($d){Write-Output ('Disk: '+$d.FriendlyName+'  Bus='+$d.BusType+"
             "'  Health='+$d.HealthStatus+'  Status='+$d.OperationalStatus+"
             "'  PartitionStyle='+$d.PartitionStyle+"
             "'  SizeGB='+[math]::Round($d.Size/1GB,2))};"
             "$pd=Get-PhysicalDisk -ErrorAction SilentlyContinue | "
             "Where-Object {$_.DeviceId -eq '" +
             std::to_string(diskNumber) +
             "'};"
             "if($pd){Write-Output ('PhysicalDisk: Health='+$pd.HealthStatus+"
             "'  Media='+$pd.MediaType)}"
             "else{Write-Output 'PhysicalDisk: no SMART/health data (normal for USB sticks)'};";
    }
    return s;
}

// Split: shrink the selected partition by newSizeMB, create a new partition
// in the freed space, format it and let Windows assign a drive letter.
inline std::string BuildSplitScript(char letter, int diskNumber,
                                    long long newSizeMB,
                                    const std::string& fs,
                                    const std::string& label) {
    std::string L(1, UpperLetter(letter));
    std::string s = PsHeader() + PsUsbGuard(diskNumber);
    s += "$p=Get-Partition -DriveLetter '" + L + "';"
         "if($p.DiskNumber -ne " + std::to_string(diskNumber) +
         "){throw 'Drive letter no longer belongs to the selected USB disk. Aborting.'};"
         "$sup=Get-PartitionSupportedSize -DriveLetter '" + L + "';"
         "$target=$p.Size-(" + std::to_string(newSizeMB) + "MB);"
         "if($target -lt $sup.SizeMin){throw ('Cannot shrink that much. "
         "Minimum size for this partition is '+[math]::Round($sup.SizeMin/1MB)+' MB.')};"
         "Write-Output ('Shrinking " + L + ": to '+[math]::Round($target/1MB)+' MB ...');"
         "Resize-Partition -DriveLetter '" + L + "' -Size $target;"
         "$np=New-Partition -DiskNumber " + std::to_string(diskNumber) +
         " -UseMaximumSize -AssignDriveLetter;"
         "Write-Output ('Created partition '+$np.DriveLetter+': - formatting as " + fs + " ...');"
         "Format-Volume -DriveLetter $np.DriveLetter -FileSystem " + fs +
         " -NewFileSystemLabel '" + label + "' -Confirm:$false | Out-Null;"
         "Write-Output ('Done. New partition is '+$np.DriveLetter+': (" + label + ")');";
    return s;
}

// Combine, mode 0: extend the selected partition into adjacent unallocated
// space only (nothing is deleted).
// Combine, mode 1: delete every OTHER partition on the same USB disk first
// (their data is lost), then extend as far as possible.
inline std::string BuildCombineScript(char letter, int diskNumber, int mode) {
    std::string L(1, UpperLetter(letter));
    std::string s = PsHeader() + PsUsbGuard(diskNumber);
    s += "$p=Get-Partition -DriveLetter '" + L + "';"
         "if($p.DiskNumber -ne " + std::to_string(diskNumber) +
         "){throw 'Drive letter no longer belongs to the selected USB disk. Aborting.'};"
         "$before=$p.Size;";
    if (mode == 1) {
        s += "Get-Partition -DiskNumber " + std::to_string(diskNumber) +
             " | Where-Object {$_.DriveLetter -ne '" + L +
             "'} | ForEach-Object {"
             "Write-Output ('Removing partition '+$_.PartitionNumber+"
             "' ('+[math]::Round($_.Size/1MB)+' MB) ...');"
             "Remove-Partition -DiskNumber " + std::to_string(diskNumber) +
             " -PartitionNumber $_.PartitionNumber -Confirm:$false};";
    }
    s += "$sup=Get-PartitionSupportedSize -DriveLetter '" + L + "';"
         "if($sup.SizeMax -le $before){"
         "Write-Output 'No adjacent unallocated space to extend into. "
         "If the free space is BEFORE this partition, use Force Format with "
         "\"Rebuild whole stick\" instead.';exit 0};"
         "Resize-Partition -DriveLetter '" + L + "' -Size $sup.SizeMax;"
         "$after=(Get-Partition -DriveLetter '" + L + "').Size;"
         "Write-Output ('Done. " + L + ": grew from '+[math]::Round($before/1MB)+"
         "' MB to '+[math]::Round($after/1MB)+' MB.');";
    return s;
}

// Force rebuild: wipe the partition table of the whole USB stick, create one
// fresh MBR partition using all space, format it. This is the fix for sticks
// with a corrupt partition table, wrong capacity, or a RAW/unreadable volume.
inline std::string BuildRebuildScript(int diskNumber, const std::string& fs,
                                      const std::string& label, bool quick) {
    std::string s = PsHeader() + PsUsbGuard(diskNumber);
    s += "Write-Output 'Clearing partition table ...';"
         "Clear-Disk -Number " + std::to_string(diskNumber) +
         " -RemoveData -RemoveOEM -Confirm:$false;"
         "$d=Get-Disk -Number " + std::to_string(diskNumber) + ";"
         "if($d.PartitionStyle -eq 'RAW'){"
         "Initialize-Disk -Number " + std::to_string(diskNumber) +
         " -PartitionStyle MBR};"
         "$np=New-Partition -DiskNumber " + std::to_string(diskNumber) +
         " -UseMaximumSize -AssignDriveLetter;"
         "Write-Output ('Formatting '+$np.DriveLetter+': as " + fs + " ...');"
         "Format-Volume -DriveLetter $np.DriveLetter -FileSystem " + fs +
         " -NewFileSystemLabel '" + label + "' -Confirm:$false";
    if (!quick) s += " -Full";  // Format-Volume is quick unless -Full
    s += " | Out-Null;"
         "Write-Output ('Done. Stick rebuilt as '+$np.DriveLetter+': (" + label + ")');";
    return s;
}

// Base64 of the UTF-16LE script, for powershell -EncodedCommand. Avoids all
// quoting problems and needs no temporary files (keeps the app portable).
inline std::string Base64EncodeUtf16(const std::string& ascii) {
    static const char* table =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string bytes;
    bytes.reserve(ascii.size() * 2);
    for (char c : ascii) {
        bytes.push_back(c);
        bytes.push_back('\0');
    }
    std::string out;
    size_t i = 0;
    while (i + 3 <= bytes.size()) {
        unsigned n = (static_cast<unsigned char>(bytes[i]) << 16) |
                     (static_cast<unsigned char>(bytes[i + 1]) << 8) |
                     static_cast<unsigned char>(bytes[i + 2]);
        out += table[(n >> 18) & 63];
        out += table[(n >> 12) & 63];
        out += table[(n >> 6) & 63];
        out += table[n & 63];
        i += 3;
    }
    size_t rem = bytes.size() - i;
    if (rem == 1) {
        unsigned n = static_cast<unsigned char>(bytes[i]) << 16;
        out += table[(n >> 18) & 63];
        out += table[(n >> 12) & 63];
        out += "==";
    } else if (rem == 2) {
        unsigned n = (static_cast<unsigned char>(bytes[i]) << 16) |
                     (static_cast<unsigned char>(bytes[i + 1]) << 8);
        out += table[(n >> 18) & 63];
        out += table[(n >> 12) & 63];
        out += table[(n >> 6) & 63];
        out += "=";
    }
    return out;
}

inline std::string BuildPowerShellCommand(const std::string& script) {
    return "powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass "
           "-EncodedCommand " +
           Base64EncodeUtf16(script);
}

}  // namespace usbmaster
