#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
assemble_mio_repo.py — достраивает обвязку DDNet вокруг «урезанного» сурса.

Телефонная копия сурса Mio может содержать только исходники: «плоский» набор
папок base/engine/game/... в корне (это содержимое src/ репозитория) без
файлов сборки. Скрипт:

  1. переносит «плоские» папки DDNet-src в src/ (идемпотентно);
  2. определяет базу по src/game/version.h (GAME_RELEASE_VERSION_INTERNAL,
     по умолчанию 19.8) и при нехватке обвязки клонирует DDNet этого тега
     (sparse: cmake, datasrc, data, other, scripts — корневые файлы
     прикладываются сами);
  3. докладывает обвязку в дерево БЕЗ перезаписи файлов сурса
     (no-clobber): CMakeLists.txt, cmake/, datasrc/, data/, other/,
     scripts/, Cargo.toml, Cargo.lock;
  4. сверяет явные списки источников CMakeLists (set_src ...) с фактическим
     содержимым src/: ссылки на несуществующие файлы удаляются (иначе
     configure падает с «Cannot find source file»), а .cpp, добавленные
     форком и не упомянутые в списках, дописываются в подходящий таргет
     (дольше всех совпадающий по каталогу).

Запуск:
    python3 assemble_mio_repo.py [--tree DIR] [--base-dir DIR]
           [--base-ref VER] [--url URL]
По умолчанию tree = текущий каталог, base-dir = /tmp/ddnet-scaff
(клонируется при отсутствии), base-ref определяется из version.h.
"""
import argparse
import os
import re
import shutil
import subprocess
import sys

SRC_DIRS = ("base", "engine", "game", "tools", "test", "antibot",
            "rust-bridge", "steam", "masterping", "mastersrv", "macos",
            "android")
ROOT_FILES = ("CMakeLists.txt", "Cargo.toml", "Cargo.lock")
SCAFFOLD_DIRS = ("cmake", "datasrc", "data", "other", "scripts")
COMPILE_EXTS = (".cpp", ".c", ".cc", ".cxx")

SET_SRC_RE = re.compile(
    r"set_src\(\s*([A-Za-z0-9_]+)\s+(GLOB_RECURSE|GLOB)\s+([^\s()#]+)"
    r"([^)]*)\)", re.S)
SRC_PATH_RE = re.compile(r"src/[A-Za-z0-9_./+-]+\.(?:cpp|c|cc|cxx|h|hpp)")


def flatten_to_src(tree):
    """«Плоский» сурс (содержимое src/ в корне) -> layout с src/.
    android/ с android_main.cpp — это src/android (layout 19.8); без него —
    gradle-проект, остаётся в корне."""
    moved = []
    if os.path.isdir(os.path.join(tree, "src", "game")):
        return moved
    for name in sorted(os.listdir(tree)):
        p = os.path.join(tree, name)
        if name in SRC_DIRS and os.path.isdir(p):
            if name == "android" and not os.path.isfile(
                    os.path.join(p, "android_main.cpp")):
                continue
            os.makedirs(os.path.join(tree, "src"), exist_ok=True)
            shutil.move(p, os.path.join(tree, "src", name))
            moved.append(name)
    return moved


def probe_base_ref(tree):
    vh = os.path.join(tree, "src", "game", "version.h")
    if os.path.isfile(vh):
        try:
            with open(vh, encoding="utf-8", errors="replace") as f:
                t = f.read()
            m = re.search(r'#define\s+GAME_RELEASE_VERSION_INTERNAL\s+"?'
                          r"([0-9][0-9.]*[0-9])", t)
            if m:
                return m.group(1)
        except OSError:
            pass
    return "19.8"


def ensure_base(base_dir, ref, url):
    if os.path.isfile(os.path.join(base_dir, "CMakeLists.txt")) \
            and os.path.isdir(os.path.join(base_dir, "cmake")):
        return base_dir
    shutil.rmtree(base_dir, ignore_errors=True)
    r = subprocess.call(["git", "clone", "-q", "--depth", "1",
                         "--branch", ref, "--filter=blob:none", "--sparse",
                         url, base_dir])
    if r != 0:
        print("  тег %s в %s не найден — беру master" % (ref, url))
        subprocess.check_call(["git", "clone", "-q", "--depth", "1",
                               "--filter=blob:none", "--sparse", url,
                               base_dir])
    subprocess.check_call(["git", "sparse-checkout", "set"] +
                          list(SCAFFOLD_DIRS), cwd=base_dir)
    return base_dir


def merge_tree(dst, src_dir):
    """Копирует файлы из src_dir в dst, НЕ перезаписывая существующие."""
    n = 0
    if not os.path.isdir(src_dir):
        return 0
    for dp, _dns, fns in os.walk(src_dir):
        rel = os.path.relpath(dp, src_dir)
        out = dst if rel == "." else os.path.join(dst, rel)
        os.makedirs(out, exist_ok=True)
        for fn in fns:
            f = os.path.join(out, fn)
            if os.path.lexists(f):
                continue
            shutil.copy2(os.path.join(dp, fn), f)
            n += 1
    return n


def _clean_ws(txt):
    txt = re.sub(r"[ \t]+\n", "\n", txt)
    txt = re.sub(r"\n{3,}", "\n\n", txt)
    return txt


def _set_src_blocks(txt):
    """[(start, end, dir, var)] по всем set_src(...) в тексте."""
    out = []
    for m in SET_SRC_RE.finditer(txt):
        out.append([m.start(), m.end(), m.group(3).rstrip("/"), m.group(1)])
    return out


def _referenced_paths(txt, blocks):
    """Все src-пути, на которые ссылается CMakeLists: записи set_src(...)
    (относительные, разворачиваются к dir/токен) плюс полные пути src/...
    в остальном тексте (add_executable и т.п.). Токены с ${...} пропускаем."""
    refs = set()
    for m in SET_SRC_RE.finditer(txt):
        d = m.group(3).rstrip("/")
        for line in m.group(4).split("\n"):
            for tok in line.split():
                tok = tok.strip()
                if not tok or tok.startswith("#") or "$" in tok:
                    continue
                if SRC_PATH_RE.fullmatch(tok):
                    refs.add(tok)
                else:
                    refs.add(d + "/" + tok)
    for tok in SRC_PATH_RE.findall(txt):
        refs.add(tok)
    return refs


def _compile_units(root_dir):
    out = []
    for dp, _dns, fns in os.walk(root_dir):
        for fn in fns:
            if fn.endswith(COMPILE_EXTS):
                out.append(os.path.join(dp, fn))
    return out


def _remove_missing_full_paths(txt, tree):
    """Ссылки вида src/... на несуществующие файлы вне set_src-блоков
    (add_executable и пр.) — удаляем, иначе configure падает.
    src/generated/* не трогаем: это ВЫХОДЫ сборки (generate_source,
    file(MAKE_DIRECTORY)), в source-дереве их нет и быть не должно."""
    removed = 0
    protected = set()
    for ln in txt.split("\n"):
        if "GENERATED" in ln:
            protected.update(SRC_PATH_RE.findall(ln))
    for tok in sorted(set(SRC_PATH_RE.findall(txt))):
        if tok.startswith("src/generated/") or tok in protected:
            continue
        if os.path.isfile(os.path.join(tree, tok)):
            continue
        txt2 = re.sub(r"(?m)^[ \t]*" + re.escape(tok) + r"[ \t]*$\n?", " ",
                      txt)
        txt2 = re.sub(r"(?<![A-Za-z0-9_./+-])" + re.escape(tok)
                      + r"(?![A-Za-z0-9_./+-])", " ", txt2)
        if txt2 != txt:
            print("    - %s (нет файла, убрано из CMakeLists)" % tok)
            removed += 1
            txt = txt2
    return txt, removed


def reconcile_cmake(tree, base_dir=None):
    """Сверка явных списков set_src(...) с фактическим src/.

    Возвращает (removed, added, outside). Baseline по базе DDNet отсекает
    файлы, которые апстрим сам не компилирует (src/engine/external/zlib,
    glew, wavpack, mastersrv, masterping): их дописывать нельзя."""
    cm = os.path.join(tree, "CMakeLists.txt")
    with open(cm, encoding="utf-8", errors="replace") as f:
        txt = f.read()

    baseline_unref = set()
    if base_dir and os.path.isfile(os.path.join(base_dir, "CMakeLists.txt")):
        with open(os.path.join(base_dir, "CMakeLists.txt"),
                  encoding="utf-8", errors="replace") as f:
            btxt = f.read()
        bblocks = _set_src_blocks(btxt)
        brefs = _referenced_paths(btxt, bblocks)
        for p in _compile_units(os.path.join(base_dir, "src")):
            rel = os.path.relpath(p, base_dir).replace(os.sep, "/")
            if rel not in brefs:
                baseline_unref.add(rel)

    removed = 0
    # 1) ссылки на несуществующие файлы внутри set_src(...)
    while True:
        blocks = _set_src_blocks(txt)
        changed = False
        for b in blocks:
            m = SET_SRC_RE.search(txt, b[0], b[1])
            if not m:
                continue
            args = m.group(4)
            keep, drop = [], []
            for line in args.split("\n"):
                for tok in line.split():
                    tok = tok.strip()
                    if (not tok or tok.startswith("#") or "$" in tok):
                        continue
                    full = tok if SRC_PATH_RE.fullmatch(tok) \
                        else b[2] + "/" + tok
                    (keep if os.path.isfile(os.path.join(tree, full))
                     else drop).append((tok, full))
            if not drop:
                continue
            new_args = args
            for tok, _full in drop:
                new_args = re.sub(r"(?m)^[ \t]*" + re.escape(tok)
                                  + r"[ \t]*$\n?", " ", new_args)
                new_args = re.sub(r"(?<![A-Za-z0-9_./+-])" + re.escape(tok)
                                  + r"(?![A-Za-z0-9_./+-])", " ", new_args)
            new_call = m.group(0).replace(args, new_args, 1)
            txt = txt[:m.start()] + new_call + txt[m.end():]
            for _tok, full in drop:
                print("    - %s (нет файла, убрано из %s)" % (full, b[3]))
            removed += len(drop)
            changed = True
        if not changed:
            break
    # 1b) полные пути src/... вне set_src
    txt, n = _remove_missing_full_paths(txt, tree)
    removed += n

    # 2) .cpp без ссылки в таргетах — дописываем (кроме baseline апстрима)
    blocks = _set_src_blocks(txt)
    referenced = _referenced_paths(txt, blocks)
    outside = []
    added = 0
    for full in sorted(os.path.relpath(p, tree).replace(os.sep, "/")
                       for p in _compile_units(os.path.join(tree, "src"))):
        if full in referenced or full in baseline_unref:
            continue
        best = None
        for b in blocks:
            d = b[2]
            if full.startswith(d + "/"):
                depth = d.count("/")
                if best is None or depth > best[0]:
                    best = (depth, b)
        if best is None:
            outside.append(full)
            continue
        b = best[1]
        m = SET_SRC_RE.search(txt, b[0], b[1])
        if not m:
            outside.append(full)
            continue
        rel = os.path.relpath(full, b[2]).replace(os.sep, "/")
        args = m.group(4)
        entries = []
        for line in args.split("\n"):
            for tok in line.split():
                tok = tok.strip()
                if tok and not tok.startswith("#"):
                    entries.append(tok)
        if rel in entries:
            referenced.add(full)
            continue
        entries = sorted(set(entries + [rel]), key=str.lower)
        indent_m = re.search(r"\n([ \t]+)", m.group(0))
        indent = indent_m.group(1) if indent_m else "  "
        new_args = "\n" + ("\n".join(indent + e for e in entries)) + "\n  "
        new_call = m.group(0).replace(args, new_args, 1)
        txt = txt[:m.start()] + new_call + txt[m.end():]
        print("    + %s (добавлен в таргет %s)" % (full, b[3]))
        added += 1
        blocks = _set_src_blocks(txt)
        referenced.add(full)

    txt = _clean_ws(txt)
    with open(cm, "w", encoding="utf-8", newline="\n") as f:
        f.write(txt)
    return removed, added, outside


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--tree", default=".")
    ap.add_argument("--base-dir", default="/tmp/ddnet-scaff")
    ap.add_argument("--base-ref", default=None)
    ap.add_argument("--url", default="https://github.com/ddnet/ddnet")
    args = ap.parse_args()
    tree = os.path.abspath(args.tree)

    moved = flatten_to_src(tree)
    if moved:
        print("  «плоский» сурс: перенёс в src/: %s" % ", ".join(moved))
    if not os.path.isdir(os.path.join(tree, "src", "game")):
        print("ОШИБКА: нет ни src/game, ни «плоских» папок game/engine/base "
              "— это не DDNet-семья")
        return 1

    ref = args.base_ref or probe_base_ref(tree)
    need = (not os.path.isfile(os.path.join(tree, "CMakeLists.txt"))
            or any(not os.path.isdir(os.path.join(tree, d))
                   for d in SCAFFOLD_DIRS))
    if not need:
        print("  обвязка на месте (CMakeLists.txt, cmake/, datasrc/, "
              "data/, other/, scripts/) — сборка не требуется")
        return 0
    print("  не хватает обвязки — база DDNet %s (%s)" % (ref, args.url))
    base = ensure_base(args.base_dir, ref, args.url)
    n = 0
    for rf in ROOT_FILES:
        src_f = os.path.join(base, rf)
        dst_f = os.path.join(tree, rf)
        if os.path.isfile(src_f) and not os.path.isfile(dst_f):
            shutil.copy2(src_f, dst_f)
            n += 1
    for d in SCAFFOLD_DIRS:
        n += merge_tree(os.path.join(tree, d), os.path.join(base, d))
    print("  восстановлено файлов обвязки: %d" % n)

    removed, added, outside = reconcile_cmake(tree, base)
    print("  сверка списков CMake: убрано ссылок %d, добавлено .cpp %d, "
          "вне таргетов %d" % (removed, added, len(outside)))
    for p in outside:
        print("    ! %s (нет подходящего таргета — как mastersrv/masterping "
              "в апстриме)" % p)
    ok = os.path.isfile(os.path.join(tree, "CMakeLists.txt"))
    print("  %s" % ("дерево собрано, можно конфигурировать" if ok
                    else "ОШИБКА: CMakeLists.txt не появился"))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
