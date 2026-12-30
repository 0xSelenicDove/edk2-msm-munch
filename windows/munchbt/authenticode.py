"""Just enough Authenticode to test-sign a Windows driver package without Windows: PE files and the
catalog.  The layouts copy what Inf2Cat and Set-AuthenticodeSignature produce; test_munchbt.py
compares them with files made by those tools."""
import datetime
import functools
import hashlib
import struct

from cryptography import x509
from cryptography.exceptions import InvalidSignature
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import padding, rsa
from cryptography.x509.oid import ExtendedKeyUsageOID, NameOID

from der import NULL, body, children, header, octets, oid, seq, set_of, tlv

MICROSOFT = "1.3.6.1.4.1.311."
SHA256 = seq(oid("2.16.840.1.101.3.4.2.1"), NULL)
RSA = seq(oid("1.2.840.113549.1.1.1"), NULL)
SIGNED_DATA = oid("1.2.840.113549.1.7.2")
CONTENT_TYPE = oid("1.2.840.113549.1.9.3")
MESSAGE_DIGEST = oid("1.2.840.113549.1.9.4")
INDIRECT_DATA = oid(MICROSOFT + "2.1.4")
CATALOG = oid(MICROSOFT + "10.1")

PE_FLAGS_FILE = bytes.fromhex("030100")
PE_FLAGS_CATALOG = bytes.fromhex("030205A0")
NAME_VALUE_FLAGS = bytes.fromhex("020410010001")
CERTIFICATE_HEADER = struct.Struct("<IHH")          # length, revision, type
CERTIFICATE_REVISION_2 = 0x0200
CERTIFICATE_PKCS7 = 2
KEY_BITS = 2048
VALID_YEARS = 10


# ---------------------------------------------------------------- PE files

def pe_layout(data):
    """Offsets of the checksum and of the security directory entry."""
    if data[:2] != b"MZ":
        raise ValueError("not a Windows program file")
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    if data[pe:pe + 4] != b"PE\0\0" or struct.unpack_from("<H", data, pe + 24)[0] != 0x20B:
        raise ValueError("not a 64-bit Windows program file")
    return pe + 24 + 64, pe + 24 + 112 + 4 * 8


def _signature_range(data):
    """(start, size) of the signature, which must be the last thing in the file.  Size 0: none."""
    start, size = struct.unpack_from("<2I", data, pe_layout(data)[1])
    if size and start + size != len(data):
        raise ValueError("the signature is not at the end of the file")
    return start, size


def pe_hash(data, algorithm="sha256"):
    checksum, security = pe_layout(data)
    start, size = _signature_range(data)
    end = start if size else len(data)
    digest = hashlib.new(algorithm)
    for part in (data[:checksum], data[checksum + 4:security], data[security + 8:end]):
        digest.update(part)
    if not size:
        digest.update(bytes(-len(data) % 8))        # the padding that signing adds
    return digest.digest()


def pe_checksum(data):
    checksum, _ = pe_layout(data)
    plain = data[:checksum] + bytes(4) + data[checksum + 4:] + bytes(len(data) % 2)
    total = sum(struct.unpack(f"<{len(plain) // 2}H", plain))
    while total >> 16:
        total = (total & 0xFFFF) + (total >> 16)
    return total + len(data)


def pe_strip(data):
    """The file without its signature."""
    start, size = _signature_range(data)
    if not size:
        return bytes(data)
    security = pe_layout(data)[1]
    return bytes(data[:security] + bytes(8) + data[security + 8:start])


def _indirect_pe(digest, flags):
    return seq(seq(oid(MICROSOFT + "2.1.15"), seq(flags, tlv(0xA0, tlv(0xA2, tlv(0x80))))),
               seq(SHA256, octets(digest)))


def _indirect_flat(digest):
    return seq(seq(oid(MICROSOFT + "2.1.25"), tlv(0xA2, tlv(0x80))), seq(SHA256, octets(digest)))


def pe_sign(data, signer):
    plain = pe_strip(data)
    plain += bytes(-len(plain) % 8)
    pkcs7 = signer.signed_data(INDIRECT_DATA, _indirect_pe(pe_hash(plain), PE_FLAGS_FILE))
    pkcs7 += bytes(-len(pkcs7) % 8)
    size = CERTIFICATE_HEADER.size + len(pkcs7)
    out = bytearray(plain + CERTIFICATE_HEADER.pack(size, CERTIFICATE_REVISION_2, CERTIFICATE_PKCS7) + pkcs7)
    checksum, security = pe_layout(out)
    struct.pack_into("<2I", out, security, len(plain), size)
    struct.pack_into("<I", out, checksum, pe_checksum(bytes(out)))
    return bytes(out)


def _damaged_is_value_error(function):
    """Damaged data can break the parsing anywhere; callers get one kind of error."""
    @functools.wraps(function)
    def wrapper(data):
        try:
            return function(data)
        except (IndexError, KeyError, struct.error) as problem:
            raise ValueError("damaged signature data") from problem
    return wrapper


@_damaged_is_value_error
def verify_pe(data):
    """Raises ValueError unless signature, hash and checksum are right.  Returns the certificate."""
    checksum, _ = pe_layout(data)
    start, size = _signature_range(data)
    if not size:
        raise ValueError("not signed")
    kind, content, certificate = verify(data[start + CERTIFICATE_HEADER.size:])
    if kind != INDIRECT_DATA or body(children(body(children(body(content))[1]))[1]) != pe_hash(data):
        raise ValueError("the signature belongs to other content")
    if struct.unpack_from("<I", data, checksum)[0] != pe_checksum(data):
        raise ValueError("wrong checksum")
    return certificate


# ---------------------------------------------------------------- catalog

def _name_value(name, value):
    return seq(tlv(0x1E, name.encode("utf-16-be")), NAME_VALUE_FLAGS, octets(value.encode("utf-16-le") + b"\0\0"))


def _attribute(kind, value):
    return seq(oid(MICROSOFT + kind), set_of(value))


def file_digest(data, algorithm="sha256"):
    """The hash by which a catalog knows a file."""
    return pe_hash(data, algorithm) if data[:2] == b"MZ" else hashlib.new(algorithm, data).digest()


def _members(name, data, os_attribute):
    """A file is listed twice: by SHA-256 with the signed hash, and by SHA-1."""
    is_pe = data[:2] == b"MZ"
    common = [_attribute("12.2.3", tlv(0x80) if is_pe else tlv(0x82)),
              _attribute("12.2.1", _name_value("OSAttr", os_attribute)),
              _attribute("12.2.1", _name_value("File", name))]
    digest = file_digest(data)
    signed = _indirect_pe(digest, PE_FLAGS_CATALOG) if is_pe else _indirect_flat(digest)
    return [(digest, [*common, _attribute("2.1.4", signed)]), (file_digest(data, "sha1"), common)]


def catalog_content(files, hardware_ids, systems, identifier, stamp, os_attribute="2:10.0"):
    """files: {lower case name: content}; hardware_ids in lower case, in the order of the INF."""
    members = sorted((m for name, data in files.items() for m in _members(name, data, os_attribute)),
                     key=lambda member: member[0])
    listed = [seq(octets(tag), tlv(0x31, *attributes)) for tag, attributes in members]
    names = [("OS", systems)] + [(f"HWID{i}", value) for i, value in enumerate(hardware_ids, 1)]
    extensions = [seq(oid(MICROSOFT + "12.2.1"), octets(_name_value(*pair))) for pair in names]
    return seq(seq(oid(MICROSOFT + "12.1.1")), octets(identifier), tlv(0x17, stamp.encode("ascii")),
               seq(oid(MICROSOFT + "12.1.3"), NULL), seq(*listed), tlv(0xA0, seq(*extensions)))


def catalog_tags(content):
    """The file hashes that a catalog lists."""
    return {body(children(body(member))[0]) for member in children(body(children(body(content))[4]))}


# ---------------------------------------------------------------- PKCS #7

class Signer:
    """A throw-away test certificate.  The private key exists only in the memory of this program."""

    def __init__(self, subject):
        now = datetime.datetime.now(datetime.timezone.utc).replace(microsecond=0)
        name = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, subject)])
        usage = dict.fromkeys(("content_commitment", "key_encipherment", "data_encipherment", "key_agreement",
                               "key_cert_sign", "crl_sign", "encipher_only", "decipher_only"), False)
        self._key = rsa.generate_private_key(public_exponent=65537, key_size=KEY_BITS)
        certificate = (
            x509.CertificateBuilder().subject_name(name).issuer_name(name).public_key(self._key.public_key())
            .serial_number(x509.random_serial_number())
            .not_valid_before(now - datetime.timedelta(days=1))         # the phone's clock may be behind
            .not_valid_after(now + datetime.timedelta(days=365 * VALID_YEARS))
            .add_extension(x509.KeyUsage(digital_signature=True, **usage), critical=True)
            .add_extension(x509.ExtendedKeyUsage([ExtendedKeyUsageOID.CODE_SIGNING]), critical=False)
            .sign(self._key, hashes.SHA256()))
        self.certificate = certificate.public_bytes(serialization.Encoding.DER)

    def signed_data(self, content_type, content):
        fields = children(body(children(body(self.certificate))[0]))
        serial, issuer = fields[1], fields[3]
        signed = set_of(
            seq(oid(MICROSOFT + "2.1.12"), set_of(seq(tlv(0xA0, tlv(0x80)), tlv(0xA1, tlv(0x80))))),
            seq(CONTENT_TYPE, set_of(content_type)),
            seq(oid(MICROSOFT + "2.1.11"), set_of(seq(oid(MICROSOFT + "2.1.21")))),
            seq(MESSAGE_DIGEST, set_of(octets(hashlib.sha256(body(content)).digest()))))
        signature = self._key.sign(signed, padding.PKCS1v15(), hashes.SHA256())
        info = seq(b"\x02\x01\x01", seq(issuer, serial), SHA256, b"\xA0" + signed[1:], RSA, octets(signature))
        return seq(SIGNED_DATA, tlv(0xA0, seq(
            b"\x02\x01\x01", tlv(0x31, SHA256), seq(content_type, tlv(0xA0, content)),
            tlv(0xA0, self.certificate), tlv(0x31, info))))


@_damaged_is_value_error
def verify(pkcs7):
    """Checks a signature made here or by Windows' tools.  Returns (content type, content, certificate);
    raises ValueError.  Says nothing about whether the certificate is trusted."""
    pkcs7 = pkcs7[:sum(header(pkcs7))]
    _, _, content_info, certificates, infos = children(body(body(children(body(pkcs7))[1])))
    content_type, wrapped = children(body(content_info))
    content, certificate = body(wrapped), body(certificates)
    info = children(body(children(body(infos))[0]))
    pairs = [children(body(attribute)) for attribute in children(body(info[3]))]
    attributes = {kind: children(body(values))[0] for kind, values in pairs}
    if attributes[CONTENT_TYPE] != content_type:
        raise ValueError("wrong content type")
    if body(attributes[MESSAGE_DIGEST]) != hashlib.sha256(body(content)).digest():
        raise ValueError("wrong content hash")
    fields = children(body(children(body(certificate))[0]))
    if info[1] != seq(fields[3], fields[1]):
        raise ValueError("signed with another certificate")
    try:
        x509.load_der_x509_certificate(certificate).public_key().verify(
            body(info[5]), b"\x31" + info[3][1:], padding.PKCS1v15(), hashes.SHA256())
    except InvalidSignature:
        raise ValueError("wrong signature") from None
    return content_type, content, certificate
