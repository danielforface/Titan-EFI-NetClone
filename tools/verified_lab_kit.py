"""Build a small lab kit from a fully successful CI run. No images or captures."""
from pathlib import Path
import csv
import hashlib
import json
import os
import shutil


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def check(ok, detail):
    if not ok:
        raise ValueError(detail)


def main():
    src = "4a5ee1b1927913fed2e283078aa9efe6d6e41300c598b61a9877f30165a5b9ca"
    root = Path("records")
    efi = root / "NetCloneApp-X64-UEFI/NetCloneApp-CI.efi"
    bins = {"before": sha(root / "Reference-362/Reference-362.efi"), "after": sha(efi)}
    check(bins["before"] != bins["after"], "identical builds")
    out = Path("titan-kit")
    out.mkdir()
    rows = []
    pairs = [(root / f"Paired-300MiB-{order}-{n}", n, order, "UDP", "tcg")
             for n in (1, 2) for order in ("AB", "BA")]
    for n in (1, 4):
        base = root / f"Switched-300MiB-{n}"
        pairs.append((base, n, "AB", "switch", "tcg"))
        if (base / "kvm").exists():
            pairs.append((base / "kvm", n, "AB", "switch", "kvm"))
        else:
            check((base / "kvm-unavailable.txt").is_file(), "missing KVM status")
    for folder, n, order, wire, accel in pairs:
        for version in ("before", "after"):
            loc = folder / version
            case = json.loads((loc / "case.json").read_bytes())
            check(case["binary_sha256"] == bins[version] and case["source_sha256"] == src
                  and case["clients"] == n, loc)
            requests = ""
            if wire == "UDP":
                data = json.loads((loc / "packets.json").read_bytes())
                check(case["verified"] and case["mib"] == 300 and data["status"] == "TIMED"
                      and data["capture_complete"] and data["source_bytes"] == 314572800, loc)
                seconds = data["elapsed_us"] / 1e6
                repeats = data["server"]["counts"].get("repeat_data_by_id", 0)
                requests = data["aggregate"]["requested"]
            else:
                check(case["success"] and case["accel"] == accel and case["bytes"] == 314572800
                      and case["destination_sha256"] == [src]*n, loc)
                switch = case["host_switch"]
                seconds = switch["first_data_to_last_flush_s"]
                repeats = switch["repeated_data"]
            check(seconds > 0 and repeats >= 0, loc)
            rows.append([wire, accel, n, order, version, f"{seconds:.6f}", f"{300/seconds:.4f}",
                         repeats, requests, bins[version], src])
    with (out / "results.csv").open("w", newline="", encoding="utf-8") as handle:
        writer = csv.writer(handle)
        writer.writerow(["network", "cpu", "clients", "order", "version", "seconds",
                         "MiB_per_s", "repeated_data", "bitmap_requested_records",
                         "efi_sha256", "source_sha256"])
        writer.writerows(rows)
    boot = out / "EFI/BOOT/BOOTX64.EFI"
    boot.parent.mkdir(parents=True)
    shutil.copyfile(efi, boot)
    check(sha(boot) == bins["after"], "EFI copy mismatch")
    shutil.copyfile("docs/PAIRED-RAW.md", out / "METHOD.md")
    run = os.environ["GITHUB_RUN_ID"]
    url = f"https://github.com/{os.environ['GITHUB_REPOSITORY']}/actions/runs/{run}"
    ready = ", ".join(str(n) for _, n, _, _, a in pairs if a == "kvm") or "none"
    (out / "README.txt").write_text(f"""TITAN X64 | QEMU lab candidate
{url}
KVM comparison available for these receiver counts | {ready}
EFI SHA-256 | {bins['after']}

Use a spare FAT32 USB drive and an isolated lab network.
Copy the EFI directory to the USB root. Use the same EFI on all lab machines.
Deployment overwrites the target. Use blank disposable destinations only.
The synthetic RAW test file is not a Windows installation. No image is included.
Check target identity before any write. Physical performance remains unqualified.

פריסה דורסת את דיסק היעד. יש להשתמש בדיסקי ניסוי ריקים בלבד.
יש להעתיק את תיקיית EFI לשורש התקן FAT32 נפרד ולבדוק את זהות היעד לפני כל כתיבה.
החבילה נבדקה בסביבה וירטואלית. הביצועים בחומרה פיזית טרם נמדדו.

results.csv measures 300 MiB to the last complete flush acknowledgement.
A is the reference, B is the included EFI. Compare within the same pair.
The server packet clock and the host switch clock are separate.
Repeated data excludes EOF. Empty request counts mean unavailable.
""", encoding="utf-8")
    entries = sorted(p for p in out.rglob("*") if p.is_file())
    (out / "SHA256SUMS.txt").write_text("".join(
        f"{sha(p)}  {p.relative_to(out).as_posix()}\n" for p in entries), encoding="utf-8")
    with open(os.environ["GITHUB_STEP_SUMMARY"], "a", encoding="utf-8") as log:
        print("## Verified 300 MiB trials\n", file=log)
        print("|Link|CPU|Clients|Order|Build|Seconds|MiB/s|Data repeats|Bitmap records|", file=log)
        print("|---|---|---:|---|---|---:|---:|---:|---:|", file=log)
        for row in rows:
            print("|" + "|".join(map(str, row[:9])) + "|", file=log)
        print(f"\nKVM available for receiver counts {ready}. Virtual machines only.", file=log)
    print("LAB_KIT_PASS", len(rows), "transfers", sum(row[2] for row in rows), "verified targets", sha(boot))


if __name__ == "__main__":
    main()
