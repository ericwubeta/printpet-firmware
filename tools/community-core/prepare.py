"""Pack the sealed Core 1.6.6 release into the existing address-zero installer."""
import argparse
from hashlib import sha256
import json
from pathlib import Path
import re
import struct
import zlib

ROOT = Path(__file__).resolve().parent
LIMIT, DONE, SOURCE, DESTINATION = 0x310000, 0x30F000, 0x10000, 0x370000
VERSION = '1.6.6'
MARKER = b'PC166-installed\0'
TABLE_SHA = '24c0c3087457f81be878fd30144e806df84c4047e3b0dde894bbe2caf55c5492'


def require(condition, message):
    if not condition:
        raise ValueError(message)


def sha(data):
    return sha256(data).hexdigest()


def c_bytes(digest):
    return '{' + ','.join('0x' + digest[i:i + 2] for i in range(0, 64, 2)) + '}'


def main():
    parser = argparse.ArgumentParser()
    for name in ('application', 'output'):
        parser.add_argument('--' + name, type=Path, required=True)
    parser.add_argument('--expected-sha', required=True)
    parser.add_argument('--locale', choices=['cn','en'], required=True)
    parser.add_argument('--bootloader', type=Path)
    parser.add_argument('--partitions', type=Path)
    args = parser.parse_args()

    require(re.fullmatch(r'[0-9a-f]{64}', args.expected_sha), 'Expected a pinned application SHA256')
    raw = args.application.read_bytes()
    require(176 <= len(raw) <= 0x400000 and sha(raw) == args.expected_sha, 'Wrong sealed application')
    require(raw[0] == 0xE9 and struct.unpack_from('<H', raw, 12)[0] == 5, 'Not an ESP32-C3 image')
    desc = raw[:1024].find(struct.pack('<I', 0xABCD5432))
    require(desc >= 0 and raw[desc + 16:desc + 48].split(b'\0')[0] == VERSION.encode(), 'Wrong application version')
    require(sha(raw[:-32]) == raw[-32:].hex(), 'Application ESP image checksum differs')
    region = {"cn":"china","en":"global"}[args.locale]
    require(("$('#region').value='" + region + "'").encode() in raw, 'Incorrect region default')
    require(all(marker not in raw for marker in (b'1.6.6-local.1', b'1.6.6-sim.1', b'1 real + 7 simulated')),
            'Local test build cannot become the community firmware')

    compressor = zlib.compressobj(level=9, wbits=11)
    packed = compressor.compress(raw) + compressor.flush()
    require(zlib.decompress(packed) == raw, 'Compression roundtrip failed')
    require(SOURCE + len(packed) <= DONE, 'Compressed payload exceeds the safe staging range')
    part = dict(name='application', source=SOURCE, destination=DESTINATION,
                packedBytes=len(packed), rawBytes=len(raw), packedSha256=sha(packed), rawSha256=sha(raw))
    serialized = struct.pack('<IIII', SOURCE, DESTINATION, len(packed), len(raw)) + \
        bytes.fromhex(part['packedSha256']) + bytes.fromhex(part['rawSha256'])
    manifest = dict(format='printpet-core-community-compressed-v1', version=VERSION,
                    projectId=1209, priorPublicRevision=7730, language=args.locale,
                    windowBits=11, imageBytes=LIMIT, markerOffset=DONE, markerHex=MARKER.hex(),
                    protectedStart=LIMIT, protectedEnd=DESTINATION, parts=[part],
                    networkSettingsResetOnCommunityInstall=True,
                    physicalInstallerValidation='not_run', applicationUnchanged=True)

    args.output.mkdir(parents=True, exist_ok=True)
    if args.bootloader or args.partitions:
        require(args.bootloader and args.partitions, 'Supply both the bootloader and partition table')
        boot, table = args.bootloader.read_bytes(), args.partitions.read_bytes()
        require(0 < len(boot) <= 0x8000 and boot[0] == 0xE9, 'Invalid bootloader')
        require(sha(table) == TABLE_SHA and len(table) == 3072, 'Wrong shared partition table')
        require(serialized in boot, 'Bootloader embeds a different payload descriptor')
        require(MARKER in boot, 'Wrong bootloader completion record')
        image = bytearray(b'\xff' * LIMIT)
        image[:len(boot)] = boot
        image[0x8000:0x8000 + len(table)] = table
        image[SOURCE:SOURCE + len(packed)] = packed
        require(image[DONE:] == b'\xff' * 4096, 'Completion sector must start erased')
        require(image[0x9000:0x10000] == b'\xff' * 0x7000, 'Unexpected contents in the NVS/PHY range')
        (args.output / f'PrintPet-Core-{VERSION}-community-{args.locale}.bin').write_bytes(image)
        manifest.update(imageSha256=sha(image), bootloaderBytes=len(boot),
                        bootloaderSha256=sha(boot), partitionsSha256=sha(table))
    else:
        # The 1.6.2 installer hook reads the same two hashes and window size.
        header = '\n'.join([
            '/* Generated from the sealed Core 1.6.6 application. */', '#pragma once',
            '#define PP_WINDOW 2048', '#define PP_DONE_OFFSET 0x30f000',
            '#define PP_IMAGE_COUNT 1', 'static const pp_image_t images[] = {',
            '    {0x10000,0x370000,%d,%d,%s,%s},' % (len(packed), len(raw),
                c_bytes(part['packedSha256']), c_bytes(part['rawSha256'])), '};', ''])
        target = ROOT / 'installer-source/bootloader_components/printpet_install/payload.h'
        target.write_text(header, encoding='utf-8')

    (args.output / 'application.zlib').write_bytes(packed)
    (args.output / 'manifest.json').write_text(json.dumps(manifest, indent=2) + '\n', encoding='utf-8')
    print(json.dumps(manifest, indent=2))


if __name__ == '__main__':
    main()
