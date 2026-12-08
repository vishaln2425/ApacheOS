#!/usr/bin/env python3
"""Patch f1xpl/aasdk and f1xpl/openauto for GCC 13, Boost 1.84, and Qt 5.15 on Alpine musl."""
import pathlib
import re
import sys


def ensure_headers(path: pathlib.Path, headers: list[str]) -> bool:
    text = path.read_text(encoding="utf-8", errors="ignore")
    missing = [h for h in headers if f"#include {h}" not in text]
    if not missing:
        return False
    block = "\n".join(f"#include {h}" for h in missing) + "\n"
    # Insert after #pragma once if present, else at top
    if "#pragma once" in text:
        text = text.replace("#pragma once", "#pragma once\n" + block, 1)
    else:
        text = block + text
    path.write_text(text, encoding="utf-8")
    return True


def patch_tree(root: pathlib.Path) -> None:
    common_headers = ["<cstdint>", "<stdexcept>", "<memory>", "<string>"]
    for ext in ("*.hpp", "*.h", "*.cpp"):
        for p in root.rglob(ext):
            if any(part in (".git", "build") for part in p.parts):
                continue
            text = p.read_text(encoding="utf-8", errors="ignore")
            extra = list(common_headers)
            if "boost::noncopyable" in text:
                extra.append("<boost/noncopyable.hpp>")
            if "boost::asio" in text:
                extra.append("<boost/asio.hpp>")
            ensure_headers(p, extra)

    # Fix Boost.Asio deprecated/removed get_io_service() across headers and sources
    for ext in ("*.hpp", "*.h", "*.cpp"):
        for p in root.rglob(ext):
            if any(part in (".git", "build") for part in p.parts):
                continue
            text = p.read_text(encoding="utf-8", errors="ignore")
            orig = text
            if "boost::asio" in text and "<boost/asio.hpp>" not in text:
                text = "#include <boost/asio.hpp>\n" + text
            if "get_io_service()" in text:
                text = re.sub(
                    r"([\w.\->]+)->get_io_service\(\)",
                    r"static_cast<boost::asio::io_context&>(\1->context())",
                    text,
                )
                text = re.sub(
                    r"([\w.\->]+)\.get_io_service\(\)",
                    r"static_cast<boost::asio::io_context&>(\1.context())",
                    text,
                )
            if "FIPS_mode_set(" in text:
                text = re.sub(r"FIPS_mode_set\s*\([^)]*\)\s*;", "/* FIPS_mode_set removed in OpenSSL 3.0 */", text)
            if text != orig:
                p.write_text(text, encoding="utf-8")

    # Patch all CMakeLists.txt: enforce C++17 (required by Alpine 3.20 abseil/protobuf)
    for cmake in root.rglob("CMakeLists.txt"):
        if any(part in (".git", "build") for part in cmake.parts):
            continue
        text = cmake.read_text(encoding="utf-8", errors="ignore")
        orig = text
        text = re.sub(
            r"set\s*\(\s*CMAKE_CXX_STANDARD\s+\d+\s*\)",
            "set(CMAKE_CXX_STANDARD 17)",
            text,
            flags=re.IGNORECASE,
        )
        text = text.replace("${CMAKE_CXX_FLAGS_INIT}", "${CMAKE_CXX_FLAGS}")
        text = text.replace("-std=c++14", "-std=c++17").replace("-std=c++11", "-std=c++17")
        text = text.replace("cxx_std_14", "cxx_std_17").replace("cxx_std_11", "cxx_std_17")
        text = text.replace("-Werror", "")
        if cmake == root / "CMakeLists.txt" and "CMAKE_CXX_STANDARD" not in text:
            text = "set(CMAKE_CXX_STANDARD 17)\nset(CMAKE_CXX_STANDARD_REQUIRED ON)\n" + text
        if text != orig:
            cmake.write_text(text, encoding="utf-8")


if __name__ == "__main__":
    if len(sys.argv) < 2:
        print(f"Usage: {sys.argv[0]} <source_dir>", file=sys.stderr)
        sys.exit(1)
    patch_tree(pathlib.Path(sys.argv[1]))
    print(f"Patched {sys.argv[1]} for GCC 13 / Boost 1.84 / C++17")
