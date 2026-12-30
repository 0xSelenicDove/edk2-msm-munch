"""The changes that Qualcomm's files need for the QCA6390 of Xiaomi munch.  Holds none of Qualcomm's
files: whoever builds the package supplies them.

Which places need changing was found by the elish project (https://github.com/dtpmilke/elish, the
same chip in a Xiaomi Pad 5 Pro)."""
import hashlib
import struct

from authenticode import pe_checksum, pe_layout

# Drivers/Bluetooth/BTFMUART/qcbtfmuart8250.sys of WOA-Project/windows_silicon_qcom_kona
DRIVER_SHA256 = "25a362f7b81932ba60d79b6e8c7d43ee569e36918f78356a8f7ce70748e90091"
PATCHED_DRIVER_SHA256 = "9fcccde014dbb6db51bf6f66afbcd677dc31ffc4010e1ceb7cac09b4950d85d5"

# {file offset: new ARM64 instructions}.  The SHA-256 above makes sure that they land where they should.
DRIVER_CHANGES = {
    # The QCA6390 answers these commands with Command Complete: wait for that event, not a vendor event.
    0x388C: "5df5ff97",         # version request
    0x3B9C: "99f4ff97",         # build information
    0x1A9E8: "0699ff97",        # board ID
    # The fields of its version answer have other places.
    0x3A10: "e84340b9",         # product ID
    0x3A14: "e98f4079",         # ROM version
    0x3A1C: "e88b4079",         # patch version
    0x3A24: "e94b40b9",         # SoC ID, 32 bits
    # Keep the resource ID of the BT_EN pin.
    0x149D8: "680a40b9a85200b9690e40b9a95600b91b0000141f2003d51f2003d51f2003d5",
}

TLV_PATCH = 1
TLV_SETTINGS = 2
TLV_HEADER_BYTES = 4
PATCH_CHIP = struct.Struct("<HH")       # product ID, ROM version
PATCH_CHIP_OFFSET = 16
QCA6390 = (0x0010, 0x0200)
TAG_HEADER = struct.Struct("<HH8x")     # tag, length, 8 bytes that are not used here

# {tag: (byte in it, {values seen so far}, value needed)}
SETTINGS_CHANGES = {
    17: (1, {0x11, 0x0E}, 0x0E),        # UART speed after start-up: 3.2 -> 3 Mbaud, all that munchuart can do
    27: (0, {0x01, 0x00}, 0x00),        # deep sleep of the chip: off
}


def patch_driver(data):
    if hashlib.sha256(data).hexdigest() != DRIVER_SHA256:
        raise ValueError("this is not the version of qcbtfmuart8250.sys that the changes were made for")
    out = bytearray(data)
    for offset, code in DRIVER_CHANGES.items():
        new = bytes.fromhex(code)
        out[offset:offset + len(new)] = new
    struct.pack_into("<I", out, pe_layout(out)[0], pe_checksum(bytes(out)))
    if hashlib.sha256(out).hexdigest() != PATCHED_DRIVER_SHA256:
        raise ValueError("the changed driver is not the one that was tested")
    return bytes(out)


def _check_tlv(data, kind, name):
    if len(data) <= TLV_HEADER_BYTES or data[0] != kind:
        raise ValueError(f"{name} is not the kind of file it should be")
    if int.from_bytes(data[1:TLV_HEADER_BYTES], "little") != len(data) - TLV_HEADER_BYTES:
        raise ValueError(f"{name} is incomplete")


def check_patch(data):
    """The chip's firmware patch is used as it is."""
    name = "the firmware patch (htbtfw20.tlv)"
    _check_tlv(data, TLV_PATCH, name)
    if len(data) < PATCH_CHIP_OFFSET + PATCH_CHIP.size or PATCH_CHIP.unpack_from(data, PATCH_CHIP_OFFSET) != QCA6390:
        raise ValueError(f"{name} is for another chip")
    return bytes(data)


def _tags(data):
    """{tag: (offset, length)} of a settings file."""
    out, at = {}, TLV_HEADER_BYTES
    while at < len(data):
        if at + TAG_HEADER.size > len(data):
            raise ValueError("the settings file is damaged")
        tag, length = TAG_HEADER.unpack_from(data, at)
        start = at + TAG_HEADER.size
        if start + length > len(data) or tag in out:
            raise ValueError("the settings file is damaged")
        out[tag] = (start, length)
        at = start + length
    return out


def patch_settings(data):
    _check_tlv(data, TLV_SETTINGS, "the settings file (htnv20.bin)")
    out, tags = bytearray(data), _tags(data)
    for tag, (index, known, wanted) in SETTINGS_CHANGES.items():
        start, length = tags.get(tag, (0, 0))
        if index >= length:
            raise ValueError(f"the settings file has no usable tag {tag}")
        if data[start + index] not in known:
            raise ValueError(f"tag {tag} of the settings file has an unknown value {data[start + index]:#04x}")
        out[start + index] = wanted
    return bytes(out)
