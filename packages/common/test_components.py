#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
"""Contract tests for packages/common/components.sh.

The shell library is the single registry of SCOURGE components, the shared
home-screen menu blocks they own and the dependency edges between them.  These
tests keep the registry honest: a component without a package, a marker that the
codebase uses but the registry does not know (a silently deleted feature), a
dependency that does not sort before its dependant, and an unmet requirement
that nobody reports.
"""
from __future__ import annotations

import re
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
PACKAGES = HERE.parent
REPO = PACKAGES.parent
LIB = HERE / "components.sh"
MARKER_RE = re.compile(r"\b[A-Z][A-Z0-9_]{2,}_(?:260128|TILE_V2|TILE_V2_FALLBACK)\b")

failures: list[str] = []


def check(name: str, condition: bool, detail: object = None) -> None:
    if condition:
        print(f"PASS: {name}")
        return
    print(f"FAIL: {name}" + (f" ({detail})" if detail is not None else ""))
    failures.append(name)


def run(body: str) -> str:
    script = f'. "{LIB}"\n{body}\n'
    done = subprocess.run(["sh", "-c", script], capture_output=True, text=True, timeout=60)
    if done.returncode != 0:
        raise SystemExit(f"shell failure: {done.stderr}")
    return done.stdout.strip()


def rows() -> list[tuple[str, str, str, str]]:
    out = run("components_rows")
    parsed = []
    for line in out.splitlines():
        component, package, requires, blocks = line.split("|")
        parsed.append((component, package, requires, blocks))
    return parsed


def test_registry_shape() -> None:
    parsed = rows()
    check("registry is not empty", bool(parsed))
    check("every component has a package", all(package for _, package, _, _ in parsed))
    names = [component for component, _, _, _ in parsed]
    check("component names are unique", len(names) == len(set(names)), names)


def test_every_package_is_registered() -> None:
    registered = {package for _, package, _, _ in rows()}
    on_disk = {p.name for p in PACKAGES.iterdir()
               if p.is_dir() and (p / "scripts").is_dir()}
    missing = sorted(on_disk - registered - {"common", "wifi1b"})
    check("every package directory has a component", not missing, missing)
    check("no component names a package that does not exist",
          not sorted(p for p in registered if not (PACKAGES / p).is_dir()),
          sorted(p for p in registered if not (PACKAGES / p).is_dir()))


def test_markers_are_registered() -> None:
    """A marker used by an installer or an artifact must be in the registry."""
    known = set(run("printf '%s\\n' $SCOURGE_MENU_MARKERS").split())
    used: dict[str, str] = {}
    for base in sorted(PACKAGES.glob("*/")):
        for sub in ("scripts", "artifacts"):
            directory = base / sub
            if not directory.is_dir():
                continue
            for path in directory.rglob("*"):
                if not path.is_file() or path.suffix not in {".sh", ".qml", ".c", ".h", ".py"}:
                    continue
                try:
                    text = path.read_text(errors="ignore")
                except OSError:
                    continue
                for match in MARKER_RE.findall(text):
                    used.setdefault(match, str(path.relative_to(REPO)))
    unknown = sorted(marker for marker in used if marker not in known)
    check("every menu marker in the tree is registered", not unknown,
          [(m, used[m]) for m in unknown])


def test_menu_helpers() -> None:
    live = "# WIFI_PAYLOAD_260128\n# SCOURGE_APPS_CAROUSEL_260128\n# AMBIENT_TILE_V2\n"
    staged = "# WIFI_PAYLOAD_260128\n"
    with tempfile.TemporaryDirectory() as tmp:
        live_path = Path(tmp) / "live.qml"
        staged_path = Path(tmp) / "staged.qml"
        live_path.write_text(live)
        staged_path.write_text(staged)
        present = run(f'menu_markers_present "{live_path}"')
        lost = run(f'menu_markers_lost "{live_path}" "{staged_path}"')
        check("present lists the live blocks", "WIFI_PAYLOAD_260128" in present and "AMBIENT_TILE_V2" in present, present)
        foreign = run(f'menu_markers_not_owned_by_package "{live_path}" wifi')
        check("ownership helper excludes own markers and lists foreign blocks", "WIFI_PAYLOAD_260128" not in foreign and "AMBIENT_TILE_V2" in foreign and "SCOURGE_APPS_CAROUSEL_260128" in foreign, foreign)
        check("lost = live minus staged",
              "SCOURGE_APPS_CAROUSEL_260128" in lost and "AMBIENT_TILE_V2" in lost
              and "WIFI_PAYLOAD_260128" not in lost, lost)
        verdict = run(f'menu_swap_verdict "{live_path}" "{staged_path}" WIFI_PAYLOAD_260128 0 0')
        check("foreign blocks keep the live menu", verdict == "keep:foreign", verdict)
        verdict = run(f'menu_swap_verdict "{live_path}" "{staged_path}" WIFI_PAYLOAD_260128 1 0')
        check("force_menu installs anyway", verdict == "install:force_menu", verdict)
        verdict = run(f'menu_swap_verdict "{live_path}" "{staged_path}" AMBIENT_TILE_V2 0 1')
        check("subset run keeps its own tile", verdict == "keep:subset", verdict)
        verdict = run(f'menu_swap_verdict "{live_path}" "{staged_path}" BATTERY_PAYLOAD_260128 0 0')
        check("missing own tile installs and reports the loss", verdict == "install:own_missing", verdict)
        stock = Path(tmp) / "stock.qml"
        stock.write_text("// stock\n")
        verdict = run(f'menu_swap_verdict "{stock}" "{staged_path}" WIFI_PAYLOAD_260128 0 0')
        check("stock screen is replaced", verdict == "install:clean", verdict)
        verdict = run(f'menu_swap_verdict "{live_path}" "{staged_path}" WIFI_PAYLOAD_260128 0 1')
        check("a subset run keeps the menus too", verdict.startswith("keep:"), verdict)


def test_dependencies() -> None:
    check("aa needs the wifi cores (as a runtime requirement)",
          run("package_requires aa") == "?wifi-core ?wifi-bt", run("package_requires aa"))
    check("carplay needs wifi and bluetooth (as a runtime requirement)",
          run("package_requires wifi1b") == "?wifi-core ?wifi-bt", run("package_requires wifi1b"))
    check("wifi needs nothing", run("package_requires wifi") == "", run("package_requires wifi"))
    order = run("components_order battery wifi aa tweaks ambient fake-engine cand").split()
    check("wifi sorts before aa", order.index("wifi") < order.index("aa"), order)
    check("cand follows all menu swaps and AA is the final stage",
          order[-2:] == ["cand", "aa"], order)
    with_launcher = run("components_order battery wifi launcher tweaks").split()
    check("the launcher runs first: it is the app host every package registers into",
          with_launcher[0] == "launcher", with_launcher)
    check("aa and wifi1b are both ordered after wifi",
          run("components_order wifi1b aa wifi").split()[0] == "wifi",
          run("components_order wifi1b aa wifi"))
    soft = run("components_soft_missing aa").splitlines()
    check("aa without wifi is reported as a runtime note",
          any(line.startswith("aa:wifi-core:wifi") for line in soft), soft)
    check("aa with wifi has no runtime note", run("components_soft_missing aa wifi") == "",
          run("components_soft_missing aa wifi"))
    check("a runtime requirement does not fail composition", run("components_missing aa") == "",
          run("components_missing aa"))
    check("a standalone carplay bundle has no hard requirement",
          run("components_missing battery tweaks wifi1b") == "",
          run("components_missing battery tweaks wifi1b"))


def test_installer_registry_wiring() -> None:
    """The variant installers and combo composer consume the shared registry."""
    for package in ("battery", "wifi", "tweaks"):
        installer = (PACKAGES / package / "scripts" / "run_stuff.sh").read_text()
        builder = (PACKAGES / package / "scripts" / "build_payload.sh").read_text()
        check(f"{package} installer sources the payload registry",
              '[ -f "$PAYLOAD/lib/components.sh" ]' in installer
              and '. "$PAYLOAD/lib/components.sh"' in installer)
        check(f"{package} installer uses the shared swap verdict",
              "menu_swap_verdict" in installer and "menu_markers_lost" in installer)
        check(f"{package} payload includes the shared registry",
              "components.sh" in builder)

    battery = (PACKAGES / "battery" / "scripts" / "run_stuff.sh").read_text()
    check("battery foreign-marker fallback is registry-driven",
          'menu_markers_not_owned_by_package "$cur" battery' in battery
          and "for _m in BATTERY_PAYLOAD_260128" not in battery)
    check("force_menu overrides the unknown-variant foreign-marker fallback",
          'if [ "${adv_keep_foreign:-0}" = 1 ] && [ "$_force_menu" != 1 ]; then' in battery)

    compose = (PACKAGES / "compose.sh").read_text()
    check("compose sources the registry and derives package order",
          '. "$HERE/common/components.sh"' in compose and "components_order" in compose)
    check("compose rejects missing hard dependencies",
          "components_missing $SELECTED" in compose)
    check("compose reports runtime-only dependencies",
          "components_soft_missing $SELECTED" in compose)


def test_no_awk_python() -> None:
    # The unit's awk aborts and python is not installed; the registry must stay
    # inside POSIX sh.  Comments are allowed to name them.
    code = "\n".join(line.split("#", 1)[0] for line in LIB.read_text().splitlines())
    check("registry uses no awk", not re.search(r"\bawk\b", code))
    check("registry uses no python", not re.search(r"\bpython", code))


def main() -> int:
    for test in (test_registry_shape, test_every_package_is_registered, test_markers_are_registered,
                 test_menu_helpers, test_dependencies, test_installer_registry_wiring, test_no_awk_python):
        test()
    if failures:
        print(f"\n{len(failures)} check(s) failed")
        return 1
    print("\ncomponents: all checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
