#!/usr/bin/env python3
"""Read PocketOS RV32 budget runs. Instructions are never reported as time."""
import bisect
import subprocess
import sys
from collections import defaultdict
from pathlib import Path

FIELDS = ("frames", "first", "mean", "low", "high")


def parse(path):
    """Return (info, frames, profiles) from one guest run."""
    info, frames, profiles = {}, {}, {}
    for number, line in enumerate(Path(path).read_text().splitlines(), 1):
        row = line.split("\t")
        try:
            if row[0] == "I":
                info[row[1]] = row[2]
            elif row[0] == "F":
                values = dict(zip(FIELDS, map(int, row[2:7])))
                values.update(hash=row[7], stack=int(row[8]), heap=int(row[9]))
                if row[1] in frames:
                    raise ValueError("scenario listed twice")
                frames[row[1]] = values
            elif row[0] == "P#":
                profiles[row[1]] = dict(samples=int(row[2]), instructions=int(row[3]),
                                        dropped=int(row[4]), counts={})
            elif row[0] == "P":
                profiles[row[1]]["counts"][int(row[2], 16), int(row[3], 16)] = int(row[4])
            elif row[0] == "FATAL":
                raise ValueError(" ".join(row[1:]))
            elif row[0] != "W":
                raise ValueError("unknown row")
        except (IndexError, KeyError, ValueError) as error:
            raise SystemExit(f"{path}:{number}: {error}: {line!r}")
    if info.get("done") != "1":
        raise SystemExit(f"{path}: the run did not finish")
    return info, frames, profiles


def millions(count):
    return f"{count / 1e6:9.2f}"


def table(path):
    info, frames, _ = parse(path)
    print(f"PocketOS RV32 budget: {info['target']} settings, {info['display']}, "
          f"{info['frame_ms']} ms per frame, {info['apps']} apps")
    print(f"{info['compiler']}, options {info['options']}. "
          "Million retired instructions per rendered frame. Not time.\n")
    print(f"{'scenario':<22}{'frames':>7}{'first':>10}{'mean':>10}{'min':>10}{'max':>10}{'stack':>8}")
    for name, row in frames.items():
        print(f"{name:<22}{row['frames']:>7}{millions(row['first'])}{millions(row['mean'])} "
              f"{millions(row['low'])} {millions(row['high'])} {row['stack']:>7}")
    print(f"\nInit {int(info['init']) / 1e6:.2f} M instructions, stack {info['init_stack']} bytes. "
          f"Heap high-water {max(r['heap'] for r in frames.values())} bytes.")


def compare(base_path, new_path, limit):
    _, base, _ = parse(base_path)
    _, new, _ = parse(new_path)
    worse = []
    print(f"{'scenario':<22}{'base':>10}{'new':>10}{'change':>9}  frames")
    for name, row in new.items():
        if name not in base:
            print(f"{name:<22}{'':>10}{millions(row['mean'])}      new")
            continue
        old = base[name]
        change = (row["mean"] - old["mean"]) * 100.0 / old["mean"]
        same = "same" if row["hash"] == old["hash"] else "differs"
        print(f"{name:<22}{millions(old['mean'])} {millions(row['mean'])}{change:+8.1f}%  {same}")
        if change > limit:
            worse.append(name)
    missing = [name for name in base if name not in new]
    if missing:
        print(f"Not run this time: {len(missing)} of the base's {len(base)} scenarios")
    if worse:
        raise SystemExit(f"More than {limit:g}% above the base: " + ", ".join(worse))


def check(first_path, second_path):
    """Sampling may change the counts, never the frames."""
    _, first, _ = parse(first_path)
    _, second, _ = parse(second_path)
    if list(first) != list(second):
        raise SystemExit("The two runs list different scenarios")
    for name in first:
        if first[name]["hash"] != second[name]["hash"]:
            raise SystemExit(f"{name}: frames differ between the two runs")


def symbols(elf, prefix):
    """Sorted (start, end, name) for every function in the image."""
    text = subprocess.run([prefix + "nm", "-n", "-S", "-C", "--defined-only", elf],
                          check=True, capture_output=True, text=True).stdout
    found = []
    for line in text.splitlines():
        parts = line.split(None, 3)
        if len(parts) == 4 and parts[2] in "tTwW":
            found.append((int(parts[0], 16), int(parts[1], 16), parts[3]))
        elif len(parts) == 3 and parts[1] in "tTwW":
            found.append((int(parts[0], 16), 0, parts[2]))
    out = []
    for index, (start, size, name) in enumerate(found):
        # Assembly labels carry no size: they reach to the next symbol.
        end = start + size if size else (found[index + 1][0] if index + 1 < len(found) else start + 4)
        out.append((start, end, name))
    return out


def owner(table_, starts, address):
    index = bisect.bisect_right(starts, address) - 1
    if index >= 0 and table_[index][0] <= address < table_[index][1]:
        return table_[index][2]
    return "(unknown)"


def lines(elf, prefix, addresses):
    text = subprocess.run([prefix + "addr2line", "-e", elf], input="\n".join(f"{a:x}" for a in addresses),
                          check=True, capture_output=True, text=True).stdout.splitlines()
    out = {}
    for address, location in zip(addresses, text):
        location = location.split(" (discriminator")[0]
        marker = location.find("/src/")
        out[address] = location[marker + 1:] if marker >= 0 else location
    return out


def callers(table_, starts, counts):
    """Per function: samples in total, and per caller where the caller is known.

    The return address register names the caller until a routine makes a call
    of its own. After that it points back into the routine, and says nothing.
    """
    total, known = defaultdict(int), defaultdict(lambda: defaultdict(int))
    for (pc, ra), count in counts.items():
        function = owner(table_, starts, pc)
        total[function] += count
        caller = owner(table_, starts, ra)
        if caller not in (function, "(unknown)"):
            known[function][caller] += count
    return total, known


def profile(path, elf, prefix, top):
    info, frames, profiles = parse(path)
    if info.get("mode") != "profile" or not profiles:
        raise SystemExit(f"{path}: not a profile run")
    table_ = symbols(elf, prefix)
    starts = [entry[0] for entry in table_]
    where = lines(elf, prefix, sorted({pc for p in profiles.values() for pc, _ in p["counts"]}))
    print("Share of sampled instructions, and million instructions per frame.")
    print("Sampling adds between one and two percent; use the count run for totals.")
    for name, data in profiles.items():
        total = sum(data["counts"].values()) + data["dropped"]
        if not total:
            continue
        per_frame = data["instructions"] / frames[name]["frames"] / 1e6
        by_function, known = callers(table_, starts, data["counts"])
        by_line = defaultdict(int)
        for (pc, _), count in data["counts"].items():
            by_line[where[pc]] += count
        print(f"\n== {name}: {per_frame:.2f} M per frame, {total} samples")
        if data["dropped"]:
            print(f"  {data['dropped']} samples found no room and are not listed")
        for label, count in sorted(by_function.items(), key=lambda item: -item[1])[:top]:
            print(f"  {count * 100.0 / total:5.1f}% {count * per_frame / total:8.2f}  {label[:110]}")
            # Name the callers that account for a tenth of this function or more.
            for caller, part in sorted(known[label].items(), key=lambda item: -item[1])[:2]:
                if part * 10 >= count and count * 200 >= total:
                    print(f"  {'':15}  {part * 100.0 / count:3.0f}% called from {caller[:90]}")
        print("  -- by source line")
        for label, count in sorted(by_line.items(), key=lambda item: -item[1])[:top]:
            print(f"  {count * 100.0 / total:5.1f}% {count * per_frame / total:8.2f}  {label}")


def selftest():
    import contextlib
    import io
    import tempfile
    good = ("I\ttarget\ttest\nI\tdisplay\t2x2\nI\tcompiler\tGCC 1\nI\toptions\ttab5\n"
            "I\tmode\tcount\nI\tinit\t10\nI\tinit_stack\t64\n"
            "I\tapps\t1\nI\tframe_ms\t20\nF\tA\t2\t30\t20\t10\t30\t0000abcd\t128\t0\nI\tdone\t1\n")
    with tempfile.TemporaryDirectory() as folder:
        path = Path(folder) / "run.tsv"
        path.write_text(good)
        info, frames, _ = parse(path)
        assert info["target"] == "test" and frames["A"]["mean"] == 20 and frames["A"]["high"] == 30
        with contextlib.redirect_stdout(io.StringIO()) as printed:
            table(path)
        assert "GCC 1, options tab5" in printed.getvalue() and "0.00" in printed.getvalue()
        slower = Path(folder) / "slower.tsv"
        slower.write_text(good.replace("\t20\t10\t30\t", "\t22\t10\t30\t"))
        with contextlib.redirect_stdout(io.StringIO()) as printed:
            compare(path, path, 0.5)
            try:
                compare(path, slower, 0.5)
            except SystemExit as stop:
                assert "above the base" in str(stop)
            else:
                raise AssertionError("a 10% regression must fail")
        assert "+10.0%" in printed.getvalue() and "same" in printed.getvalue()
        for broken in (good.replace("I\tdone\t1\n", ""), good + "X\tjunk\n",
                       good.replace("F\tA\t2", "F\tA\tx"), good.replace("I\tdone", "FATAL\ttrap\nI\tdone")):
            path.write_text(broken)
            try:
                parse(path)
            except SystemExit:
                continue
            raise AssertionError("a damaged run must be refused")
    table_ = [(0x100, 0x110, "a"), (0x120, 0x130, "b")]
    starts = [0x100, 0x120]
    assert owner(table_, starts, 0x100) == "a" and owner(table_, starts, 0x12e) == "b"
    assert owner(table_, starts, 0x110) == "(unknown)" and owner(table_, starts, 0xff) == "(unknown)"
    # b ran 7 samples for a, 2 after a call of its own, and 1 with a stray register.
    total, known = callers(table_, starts, {(0x124, 0x104): 7, (0x128, 0x126): 2, (0x12c, 0x5000): 1})
    assert total == {"b": 10} and dict(known["b"]) == {"a": 7}
    print("RV32 budget report: parser, comparison limit, symbols and callers PASS")


def main(argv):
    try:
        if argv[:1] == ["table"] and len(argv) == 2:
            table(argv[1])
        elif argv[:1] == ["compare"] and len(argv) in (3, 4):
            compare(argv[1], argv[2], float(argv[3]) if len(argv) == 4 else 0.5)
        elif argv[:1] == ["check"] and len(argv) == 3:
            check(argv[1], argv[2])
        elif argv[:1] == ["profile"] and len(argv) in (4, 5):
            profile(argv[1], argv[2], argv[3], int(argv[4]) if len(argv) == 5 else 12)
        elif argv == ["selftest"]:
            selftest()
        else:
            raise SystemExit("usage: report.py table RUN | compare BASE NEW [PERCENT] | "
                             "check A B | profile RUN ELF TOOLPREFIX [TOP] | selftest")
    except BrokenPipeError:
        pass


if __name__ == "__main__":
    main(sys.argv[1:])
