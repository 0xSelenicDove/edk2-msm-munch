#!/usr/bin/env python3
"""Builds the Bluetooth driver package for Xiaomi munch from files that you supply.

Python 3.9 or later, on any computer:  pip install -r requirements.txt
How to get the three files and how to install the package: docs/windows-hardware-notes.md, "Bluetooth".

The result contains Qualcomm's files.  Keep it to yourself: do not publish or commit it."""
import argparse
import os
import sys
import tempfile
import time
from pathlib import Path

import authenticode
from qualcomm_files import check_patch, patch_driver, patch_settings

HERE = Path(__file__).resolve().parent
INF, CATALOG, CERTIFICATE = "munchbt.inf", "munchbt.cat", "munchbt-test.cer"
DRIVER, PATCH, SETTINGS = "qcbtfmuart8250.sys", "crbtfw20.tlv", "crnv20.bin"     # the names the driver looks for
HARDWARE_IDS = (r"acpi\ven_qcom&dev_2571&subsys_mtp08250", r"qca_shb\uart_h4_che")
SYSTEMS = "_v100_ARM64_22H2,_v100_ARM64_24H2"


def make_package(driver, patch, settings, inf):
    """Contents of the user's three files and of the INF -> {file name: content}."""
    signer = authenticode.Signer("munchbt test")
    listed = {DRIVER: authenticode.pe_sign(patch_driver(driver), signer),
              PATCH: check_patch(patch),
              SETTINGS: patch_settings(settings),
              INF: inf.replace(b"\r\n", b"\n").replace(b"\n", b"\r\n")}
    content = authenticode.catalog_content(listed, HARDWARE_IDS, SYSTEMS, os.urandom(16),
                                           time.strftime("%y%m%d%H%M%SZ", time.gmtime()))
    return {**listed, CATALOG: signer.signed_data(authenticode.CATALOG, content), CERTIFICATE: signer.certificate}


def check_package(files):
    """Checks a package the way Windows does before it installs one."""
    certificate = files[CERTIFICATE]
    kind, content, signed_by = authenticode.verify(files[CATALOG])
    if kind != authenticode.CATALOG or signed_by != certificate:
        raise ValueError("the catalog is not signed as it should be")
    if authenticode.verify_pe(files[DRIVER]) != certificate:
        raise ValueError("the driver is not signed as it should be")
    tags = authenticode.catalog_tags(content)
    for name in (DRIVER, PATCH, SETTINGS, INF):
        if authenticode.file_digest(files[name]) not in tags:
            raise ValueError(f"{name} is not in the catalog")


def write_package(files, folder):
    """The folder appears only when everything in it is written and checked."""
    folder.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=folder.parent, prefix="munchbt-") as temporary:
        draft = Path(temporary) / "package"
        draft.mkdir()
        for name, data in files.items():
            (draft / name).write_bytes(data)
        check_package({name: (draft / name).read_bytes() for name in files})
        draft.rename(folder)


def main(arguments=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--driver", type=Path, required=True, help="Qualcomm's original qcbtfmuart8250.sys")
    parser.add_argument("--patch", type=Path, required=True, help="htbtfw20.tlv from your phone")
    parser.add_argument("--settings", type=Path, required=True, help="htnv20.bin from your phone")
    parser.add_argument("--output", type=Path, default=HERE / "package", help="new folder (default: %(default)s)")
    options = parser.parse_args(arguments)
    if options.output.exists():
        parser.error(f"{options.output} exists already; delete it or choose another folder")
    try:
        files = make_package(*(path.read_bytes() for path in (options.driver, options.patch, options.settings,
                                                              HERE / INF)))
        write_package(files, options.output)
    except (OSError, ValueError) as problem:
        print(f"Not built: {problem}", file=sys.stderr)
        return 1
    print(f"Package ready in {options.output}")
    print("It contains Qualcomm's files: do not publish it.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
