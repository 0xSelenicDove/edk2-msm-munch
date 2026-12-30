"""The little DER (ASN.1) that signatures and catalogs need."""

NULL = b"\x05\x00"


def tlv(tag, *parts):
    content = b"".join(parts)
    length = len(content)
    if length < 0x80:
        return bytes([tag, length]) + content
    raw = length.to_bytes((length.bit_length() + 7) // 8, "big")
    return bytes([tag, 0x80 | len(raw)]) + raw + content


def seq(*parts):
    return tlv(0x30, *parts)


def set_of(*parts):
    return tlv(0x31, *sorted(parts))


def octets(data):
    return tlv(0x04, data)


def oid(text):
    numbers = [int(part) for part in text.split(".")]
    out = bytes([numbers[0] * 40 + numbers[1]])
    for number in numbers[2:]:
        chunk = [number & 0x7F]
        while number := number >> 7:
            chunk.append(0x80 | (number & 0x7F))
        out += bytes(reversed(chunk))
    return tlv(0x06, out)


def header(data, at=0):
    """(header length, content length) of the element at `at`."""
    first = data[at + 1]
    if first < 0x80:
        return 2, first
    count = first & 0x7F
    return 2 + count, int.from_bytes(data[at + 2:at + 2 + count], "big")


def body(element):
    start, length = header(element)
    return element[start:start + length]


def children(data):
    out, at = [], 0
    while at < len(data):
        end = at + sum(header(data, at))
        if end > len(data):
            raise ValueError("damaged signature data")
        out.append(data[at:end])
        at = end
    return out
