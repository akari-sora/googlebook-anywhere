#!/usr/bin/env python3
"""Offline check that the installer-stick docs name one build sequence.

No network, no assemble, no write-usb. A restored claim that the repo
commands cannot build the stick fails this check.
"""
import re
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
STICK = REPO / "install/stick/README.md"
ROOT_README = REPO / "README.md"
ZH_README = REPO / "README.zh-TW.md"
# The PC manual, which was the root README until it became a front page. The sentences pinned below live there.
EN_MANUAL = REPO / "docs/PC.en.md"
ZH_MANUAL = REPO / "docs/PC.md"
EN_RULES = REPO / "docs/MAINTAINING.en.md"
ZH_RULES = REPO / "docs/MAINTAINING.md"
LEGACY_EN_README = REPO / "README.en.md"
INITCALLS = REPO / "install/stick/builtin-initcalls.txt"
RESULT = REPO / "tests/stick/RESULT.md"
PINS = REPO / "install/stick/maint.pins"
FIXTURE = REPO / "tests/stick/make-maint-test.sh"
INSTALL_INTERNAL = REPO / "docs/INSTALL-INTERNAL.md"
RELEASE = REPO / "docs/RELEASE-NOTES.md"

CANNOT = "它們做不到那一步"
SEQUENCE = [
    'mkdir -p "$HOME/gbos-maint/cache"',
    'install/stick/make-maint.sh fetch --cache "$HOME/gbos-maint/cache"',
    'install/stick/make-maint.sh assemble --cache "$HOME/gbos-maint/cache" --out "$HOME/gbos-maint/maint"',
    'install/stick/make-pristine.py ~/gbos-work/build/image/googlebook-kano.img "$HOME/gbos-maint/pristine"',
    '--xbootldr "$HOME/gbos-maint/maint/xbootldr"',
    '--root "$HOME/gbos-maint/maint/root"',
    '--pristine "$HOME/gbos-maint/pristine"',
    'sudo install/write-usb.sh "$HOME/gbos-maint/stick.img" /dev/disk/by-id/usb-<你的隨身碟>',
]
EN_SEQUENCE = SEQUENCE[:-1] + [
    'sudo install/write-usb.sh "$HOME/gbos-maint/stick.img" /dev/disk/by-id/usb-<your-stick>',
]
MENU = [
    "Install Googlebook to the internal disk",
    "Update Googlebook on the internal disk (keep data)",
    "Googlebook (internal disk)",
    "Googlebook (internal disk) serial-debug",
    "沒有普通 Maintenance",
]


# Round 6: the minimal heading lint, stated in one sentence, and its known gap.
ZH_LINT_RULE = '第 2 行以後，從第 0 欄開始、以 1–6 個 `#` 加一個空白或 tab 再接 `Googlebook Anywhere v<數字>` 的行（任何版本，包括目前這一版）一律拒絕，程式碼區塊裡也一樣；要在範例裡保留這種行，就把它縮排 4 格，或把整個程式碼區塊放進清單項目或 `>` 引用（lint 不看那些地方；只把那一行放進清單或引用會變成真的標題）。其他都不檢查。'
EN_LINT_RULE = 'A line 2..N that starts at column 0 with 1-6 `#`, a space or tab, and `Googlebook Anywhere v<digit>` (any version, the current one too) is refused, also inside a code fence; to keep such a line in an example, indent it by 4 spaces, or put the whole fenced code block inside a list item or a `>` quote, which the lint does not look at (that line alone in a list or quote renders as a real heading). Nothing else is checked.'
EN_LINT_GAP = 'Known lint gap: indented, quoted, listed, setext, emphasized, linked, code-span or table forms of an older heading all pass, and so do a heading without the space or the version, 7 or more `#`, a lowercase name, and other spacing of the name'

def fail(message):
    print(f"docs-story: {message}", file=sys.stderr)
    sys.exit(1)


def doubled(text):
    """Headings, lines that are only bold text, and list items that stand twice under one "## " heading. Two branches that both
    bring the same paragraph merge without a conflict, and then it is there twice. The two languages may use the same line."""
    part, seen, out, fence = "", set(), [], False
    for line in map(str.strip, text.splitlines()):
        fence ^= line.startswith(("```", "~~~"))
        if fence or not re.match(r"#{1,6}[ \t]|[-*+][ \t]|[0-9]+\.[ \t]|\*\*[^*]+\*\*$", line):
            continue
        if line.startswith("## "):
            part = line
            key = line
        else:
            key = (part, line)
        if key in seen:
            out.append(line)
        seen.add(key)
    return out


def read(path):
    if not path.is_file():
        fail(f"missing {path.relative_to(REPO)}")
    return path.read_text(encoding="utf-8")


def main():
    stick = read(STICK)
    front_en = read(ROOT_README)
    front_zh = read(ZH_README)
    en = read(EN_MANUAL)
    zh = read(ZH_MANUAL)
    en_rules = read(EN_RULES)
    zh_rules = read(ZH_RULES)
    legacy_en = read(LEGACY_EN_README)
    if CANNOT in stick or CANNOT in zh or CANNOT in front_zh or CANNOT in read(INSTALL_INTERNAL) or CANNOT in read(RELEASE):
        fail("the stick readme says the repo commands cannot build the stick")
    for name, text in (("install/stick/README.md", stick), ("docs/PC.md", zh)):
        for piece in SEQUENCE:
            if piece not in text:
                fail(f"{name} is missing the user sequence: {piece}")
        if "--xbootldr DIR" in text or "--root DIR" in text:
            fail(f"{name} still uses a placeholder directory")
        if "Linux x86_64" not in text or "unshare -U -r -m -p --fork" not in text:
            fail(f"{name} does not state the Linux user-namespace requirement")
        if "`pack` 不是這段的輸入" not in text:
            fail(f"{name} does not keep pack off the user sequence")
        if "不要加 `--keep-data`" not in text:
            fail(f"{name} does not refuse --keep-data")
        for piece in ("54546417", "27927765504", "28000000000"):
            if piece not in text:
                fail(f"{name} is missing the stick size {piece}")
        for title in MENU:
            if title not in text:
                fail(f"{name} menu text drifted: {title}")
    for piece in EN_SEQUENCE:
        if piece not in en:
            fail(f"docs/PC.en.md is missing the user sequence: {piece}")
    for phrase in (
        "This step must be done on Linux x86_64",
        "`unshare -U -r -m -p --fork`",
        "`pack` is not an input to this section",
        "Do not add `--keep-data`",
        "There is no plain Maintenance shell",
        "54546417",
        "27927765504",
        "28000000000",
    ):
        if phrase not in en:
            fail(f"docs/PC.en.md lost the installer-stick statement {phrase!r}")
    for title in MENU[:-1]:
        if title not in en:
            fail(f"docs/PC.en.md menu text drifted: {title}")
    if "沒有 `maintenance.conf`" not in stick:
        fail("stick readme lost the maintenance.conf refusal")
    if "下面這一段可以照做。" not in stick:
        fail("stick readme lost the user-sequence lead")
    if stick.find("下面這一段可以照做。") > stick.find("### 已經有維護系統時"):
        fail("the developer stick notes moved ahead of the user sequence")
    if "提交的 `maint.pins` 組出來的維護核心是 `7.2.7-arch1-1`" not in stick:
        fail("current kernel text is not 7.2.7-arch1-1")
    if "目前的維護核心（Arch 7.2.3-arch1-3）" in stick:
        fail("current kernel text still names 7.2.3-arch1-3")
    if "2026-10-13" not in stick or "7.2.3-arch1-3" not in stick:
        fail("the 2026-10-13 kernel measurement was removed")
    if "沒有 `systemd.mask=systemd-firstboot.service`" not in stick:
        fail("recorded cmdline note lost the absent firstboot mask")
    if (
        "目前的安裝選項以 `gbos.install=1` 結尾，更新選項以 `gbos.install=1 gbos.update=1` 結尾"
        not in stick
        or "目前的安裝與更新選項仍以 `gbos.install=1` 結尾" in stick
    ):
        fail("install and update ending tokens are not both described")
    if "This tree has no separate v0.2.0 blob for fcb0e6a, so the menu check cannot prove byte equality with that commit." not in stick:
        fail("the docs claim a byte-for-byte v0.2.0 cmdline that this tree cannot show")
    if "先在 userdata 前 16 MiB（安裝程式清空的那段）與起點後 64 MiB 各植入非零資料" not in stick:
        fail("stick readme does not state that non-zero data is planted in the userdata head before (d)")
    for phrase in ("maint-pin-arch.py", "只給維護者", "maint-db.pins", "maint.pins"):
        if phrase not in stick:
            fail(f"pin-tool note lost {phrase}")
    first = read(INITCALLS).splitlines()[0]
    if "7.2.7-arch1-1" not in first or "7.2.3-arch1-3" in first:
        fail("builtin-initcalls comment does not name 7.2.7-arch1-1")
    if "mei_me_driver_init" not in read(INITCALLS):
        fail("builtin-initcalls data changed")
    result = read(RESULT)
    if "Arch 7.2.3-arch1-3" not in result:
        fail("RESULT.md rewrote the 2026-10-13 measurement")
    if "committed maint.pins uses kernel 7.2.7-arch1-1" not in result:
        fail("RESULT.md does not name the pinned kernel")
    if "2026-10-13 measurement" not in result:
        fail("RESULT.md does not label 7.2.3-arch1-3 as the 2026-10-13 measurement")
    if "USER-DATA-HEAD--" not in result or "USER-DATA-MARKER" not in result:
        fail("RESULT.md does not name both the userdata head and +64 MiB plants")
    if 'kver = "7.2.3-arch1-3"' not in read(FIXTURE):
        fail("synthetic fixture kernel was rewritten")
    if "linux-7.2.7.arch1-1-x86_64.pkg.tar.zst" not in read(PINS):
        fail("maint.pins no longer pins linux 7.2.7.arch1-1")
    if "自動旋轉與光感測" not in zh:
        fail("unrelated hardware limit was rewritten")
    neg_amdgpu = re.compile(r"(?:lacks\s+an?|no|沒有)\s*`?amdgpu`?\s*`?backend`?", re.IGNORECASE)
    for phrase in ("BSD-3-Clause", "GBOS_MINIGBM", "tools/minigbm/NOTICES.txt"):
        if phrase not in zh or phrase not in en:
            fail(f"README parity lost {phrase}")
    for rname, rtext in (("docs/PC.md", zh), ("docs/PC.en.md", en)):
        row = next((ln for ln in rtext.splitlines() if ln.startswith("| `tools/minigbm/` |")), None)
        if row is None or not all(
            tok in row
            for tok in (
                "/vendor/lib64/libminigbm_gralloc.so",
                "NOTICES.txt",
                "amdgpu_linear.c",
                "upstream-delta.patch",
            )
        ):
            fail(f"README parity lost tools/minigbm/ layout row in {rname}")
        package_name = "googlebook-anywhere-<version>.tar.gz" if rname == "docs/PC.en.md" else "googlebook-anywhere-<版本>.tar.gz"
        pkg = next((p for p in rtext.split("\n\n") if package_name in p), None)
        if pkg is None or not all(
            tok in pkg
            for tok in (
                "README.md",
                "README.zh-TW.md",
                "README.zh-CN.md",
                "README.ja.md",
                "README.en.md",
                "tools/minigbm/NOTICES.txt",
                "amdgpu_linear.c",
                "upstream-delta.patch",
            )
        ):
            fail(f"README parity lost tools/minigbm/NOTICES.txt in {rname} release-package list")
    if "[繁體中文](README.zh-TW.md)" not in front_en:
        fail("README.md does not link to the Traditional Chinese front page")
    if "[English](README.md)" not in front_zh:
        fail("README.zh-TW.md does not link to the English front page")
    if "](docs/PC.en.md)" not in front_en or "](docs/PC.md)" not in front_zh:
        fail("a front page does not link to the PC manual")
    if "[README.md](README.md)" not in legacy_en or "[繁體中文](README.zh-TW.md)" not in legacy_en:
        fail("README.en.md does not preserve the old English path with links to both front pages")
    if "## Installation" in legacy_en or "## 安裝步驟" in legacy_en:
        fail("README.en.md became a divergent front page")
    if (REPO / "docs/RELEASE-PROCESS.md").exists():
        fail("docs/RELEASE-PROCESS.md must be folded into docs/MAINTAINING.md and docs/MAINTAINING.en.md")
    if "把整個 `docs/RELEASE-NOTES.md` 原樣當成發行說明發布（不切段）" not in zh_rules or "指向同一個 tag 的 `docs/RELEASE-HISTORY.md` 完整版本紀錄絕對連結" not in zh_rules:
        fail("docs/MAINTAINING.md release rules lost the folded RELEASE-PROCESS sentence")
    if (
        "publishes the whole `docs/RELEASE-NOTES.md` verbatim as the release description (nothing is cut)" not in en_rules
        or "an absolute link to the full release history `docs/RELEASE-HISTORY.md` at the same tag" not in en_rules
    ):
        fail("docs/MAINTAINING.en.md release rules lost the folded RELEASE-PROCESS sentence")
    if "這個檔案只放目前這一版" not in zh_rules or "把上一版的整段原樣移到該檔標題下方的最前面" not in zh_rules:
        fail("docs/MAINTAINING.md lost the rule that docs/RELEASE-NOTES.md holds only the current version and the previous section moves to the top of docs/RELEASE-HISTORY.md")
    if "The file holds only the current version" not in en_rules or "move the previous current section unchanged to the top of that file" not in en_rules:
        fail("docs/MAINTAINING.en.md lost the rule that docs/RELEASE-NOTES.md holds only the current version and the previous section moves to the top of docs/RELEASE-HISTORY.md")
    for rname, rtext in (("docs/PC.md", zh), ("docs/PC.en.md", en)):
        if "| [docs/RELEASE-HISTORY.md](RELEASE-HISTORY.md)" not in rtext:
            fail(f"{rname} lost the table entry for docs/RELEASE-HISTORY.md")
    if not read(REPO / "docs/RELEASE-HISTORY.md").startswith("# Googlebook Anywhere release history\n"):
        fail("docs/RELEASE-HISTORY.md must start with its title line")
    history_path = REPO / "docs/RELEASE-HISTORY.md"
    if "只刪掉該段第 3 行的 `<!-- release-status: ... -->` 狀態註解" not in zh_rules:
        fail("docs/MAINTAINING.md lost the rule that a moved section drops its status line")
    if "dropping only that section's line 3, the `<!-- release-status: ... -->` status comment" not in en_rules:
        fail("docs/MAINTAINING.en.md lost the rule that a moved section drops its status line")
    if "the `<!-- release-status: ... -->` comment, which is dropped" not in read(REPO / "tools/release/README.md"):
        fail("tools/release/README.md lost the rule that a moved section drops its status line")
    if "發行說明必須是中英雙語" not in zh_rules or "先寫 `## 中文`" not in zh_rules or "再寫 `## English`" not in zh_rules:
        fail("docs/MAINTAINING.md lost the rule that release notes are bilingual (zh-TW then English)")
    if "the notes must be bilingual" not in en_rules or "a `## 中文` section first" not in en_rules or "then a `## English` section" not in en_rules:
        fail("docs/MAINTAINING.en.md lost the rule that release notes are bilingual (zh-TW then English)")
    if "the body must be bilingual" not in read(REPO / "tools/release/README.md") or "a `## 中文` section first" not in read(REPO / "tools/release/README.md"):
        fail("tools/release/README.md lost the rule that release notes are bilingual (zh-TW then English)")
    notes = read(RELEASE)
    i_zh, i_en = notes.find("## 中文\n"), notes.find("## English\n")
    if i_zh < 0 or i_en < 0 or i_zh > i_en:
        fail("docs/RELEASE-NOTES.md must have a ## 中文 section before a ## English section")
    history_text = read(REPO / "docs/RELEASE-HISTORY.md")
    import re as _re
    for heading in _re.findall(r"^# Googlebook Anywhere (v[0-9]+\.[0-9]+\.[0-9]+)$", history_text, _re.M):
        start = history_text.find(f"# Googlebook Anywhere {heading}\n")
        nxt = _re.search(r"^# Googlebook Anywhere v[0-9]+\.[0-9]+\.[0-9]+$", history_text[start + 1:], _re.M)
        block = history_text[start: start + 1 + nxt.start() if nxt else None]
        if "## 中文\n" not in block or "## English\n" not in block:
            fail(f"docs/RELEASE-HISTORY.md section {heading} must be bilingual (## 中文 then ## English)")
        if block.find("## 中文\n") > block.find("## English\n"):
            fail(f"docs/RELEASE-HISTORY.md section {heading} must put ## 中文 before ## English")
    # L5 (round 4): the layout after the move, the final-newline rule, the lint's best-effort
    # status and the structural guarantee are documented in all three files.
    for rname, rtext, phrases in (
        ("docs/MAINTAINING.md", zh_rules, ("第 1 行標題、第 2 行空行、接著搬進來的整段", "以恰好一個換行結尾", "盡力而為的撰寫輔助，不是 Markdown 解析器", "真正的保證是結構上的",
                             ZH_LINT_RULE, '已知漏洞：縮排、放在 `>` 引用或清單裡、setext、粗體／連結／程式碼標記或表格形式的舊版標題都會通過，`#` 後沒空白、沒有版號、7 個以上 `#`、小寫名稱或名稱裡其他空白也會通過')),
        ("docs/MAINTAINING.en.md", en_rules, ("line 1 the title, line 2 empty, the moved section", "end with exactly one newline", "best-effort authoring aid, not a Markdown parser", "The guarantee is structural",
                              EN_LINT_RULE, EN_LINT_GAP)),
        ("tools/release/README.md", read(REPO / "tools/release/README.md"), ("line 1 the title, line 2 empty, the moved section", "end with exactly one newline", "best-effort authoring aid, not a Markdown parser", "The guarantee is structural",
                                                                         EN_LINT_RULE, EN_LINT_GAP)),
    ):
        for phrase in phrases:
            if phrase not in rtext:
                fail(f"{rname} lost the release-notes rule {phrase!r}")
    # N6: the download line names the current notes and the history file, no fixed version.
    for rname, rtext in (("README.zh-TW.md", front_zh), ("README.md", front_en), ("docs/PC.md", zh), ("docs/PC.en.md", en)):
        where = "docs/" if rname.startswith("README") else ""
        line = next((l for l in rtext.splitlines() if "/-/releases)" in l and f"({where}RELEASE-NOTES.md)" in l), None)
        if line is None or f"({where}RELEASE-HISTORY.md)" not in line or re.search(r"\bv[0-9]+\.[0-9]+", line):
            fail(f"{rname} release line must link RELEASE-NOTES.md and RELEASE-HISTORY.md in docs/ without a fixed version: {line}")
    # The report-only sentence may sit in the current notes or, after a release, in the history.
    if "都只記錄不攔截（report-only），所以 `PASS` 不代表這些韌體釘選已被這個檢查核對" not in read(RELEASE) + read(history_path):
        fail("docs/RELEASE-NOTES.md and docs/RELEASE-HISTORY.md lost the phrase saying firmware-declaring drivers are report-only, so a PASS does not attest the firmware pins")
    for path in (
        REPO / "docs/COMPATIBILITY.md",
        REPO / "docs/COMPATIBILITY.en.md",
        REPO / "docs/TROUBLESHOOTING.md",
        REPO / "docs/TROUBLESHOOTING.en.md",
    ):
        lines = read(path).splitlines()
        if not any("GBOS_DEV_KERNEL_DIR" in ln and "GBOS_MINIGBM" in ln for ln in lines):
            fail(
                f"{path.relative_to(REPO)} build-requirement bullet does not name both "
                "GBOS_DEV_KERNEL_DIR and GBOS_MINIGBM"
            )
    for path in (
        EN_MANUAL,
        ZH_MANUAL,
        REPO / "docs/COMPATIBILITY.md",
        REPO / "docs/COMPATIBILITY.en.md",
        REPO / "docs/TROUBLESHOOTING.md",
        REPO / "docs/TROUBLESHOOTING.en.md",
        REPO / "profiles/amd-hx370/profile.toml",
    ):
        text = read(path)
        lines = text.splitlines()
        if neg_amdgpu.search(text):
            fail(f"{path.relative_to(REPO)} still says minigbm has no amdgpu backend")
        if path.parent == REPO / "docs" and path not in (EN_MANUAL, ZH_MANUAL):
            has_gralloc = any("backend_amdgpu" in ln and "sha256" in ln and "[gralloc]" in ln for ln in lines)
        elif path.name == "profile.toml":
            has_gralloc = (
                any("backend_amdgpu" in ln and "backend_vkms" in ln for ln in lines)
                and any("[gralloc]" in ln and "libminigbm_gralloc.so" in ln for ln in lines)
                and any("GBOS_MINIGBM" in ln and "sha256" in ln for ln in lines)
                and bool(re.search(r"^\[gralloc\]\nsha256 = \"[0-9a-f]{64}\"$", text, re.MULTILINE))
            )
        else:
            has_gralloc = (
                any("backend_amdgpu" in ln and "backend_vkms" in ln and "libminigbm_gralloc.so" in ln for ln in lines)
                and any("[gralloc]" in ln and "GBOS_MINIGBM" in ln and "sha256" in ln for ln in lines)
            )
        if not has_gralloc:
            fail(f"{path.relative_to(REPO)} does not describe the pinned backend_amdgpu gralloc")
    # The fix for external storage came with one version: "images from A or earlier" and "rebuild with B or later" have to meet.
    told = []
    for name, old, new in (
        ("docs/TROUBLESHOOTING.md", r"v([0-9.]+) 以前（含）的映像", r"用 v([0-9.]+) 或更新的版本重建映像"),
        ("docs/TROUBLESHOOTING.en.md", r"images from v([0-9.]+) or earlier", r"Rebuild the image with v([0-9.]+) or later"),
        ("docs/PC.md", r"v([0-9.]+) 以前（含）的映像", r"從 v([0-9.]+) 起建的映像"),
        ("docs/PC.en.md", r"image from v([0-9.]+) or earlier", r"images built from v([0-9.]+) on"),
    ):
        text = " ".join(read(REPO / name).split())
        for pattern in (old, new):
            if len(re.findall(pattern, text)) != 1:
                fail(f"{name} must say once which versions still have the external-storage entries, and once which do not: {pattern}")
        told.append(tuple(tuple(map(int, re.search(x, text).group(1).split("."))) for x in (old, new)))
    if len(set(told)) != 1 or told[0][1] != (*told[0][0][:2], told[0][0][2] + 1):
        fail(f"the pages name versions that do not meet for the external-storage entries (last with them, first without): {told}")
    if doubled("## A\n**x:**\n- y\n## B\n**x:**\n- y\n") or doubled("## A\n**x:**\n- y\n\n**x:**\n- y\n") != ["**x:**", "- y"]:
        fail("the check for text that stands twice does not work")
    for path in (RELEASE, REPO / "docs/UPGRADE.md", REPO / "docs/UPGRADE.en.md"):
        twice = doubled(read(path))
        if twice:
            fail(f"{path.relative_to(REPO)} says {len(twice)} lines twice in one part, the first: {twice[0][:90]}")
    print("docs-story: clean")


if __name__ == "__main__":
    main()
