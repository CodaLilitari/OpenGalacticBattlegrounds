"""Write InstallShield sets for the import tests. All the contents are ours."""
import hashlib
import struct
import zlib

SPLIT, SCRAMBLED, PACKED, ABSENT = 1, 2, 4, 8


def _deflate(data, ending=zlib.Z_FINISH):
    c = zlib.compressobj(6, zlib.DEFLATED, -15)
    return c.compress(data) + c.flush(ending)


def _pack(data, packing):
    pieces = [data[i:i + 32768] for i in range(0, len(data), 32768)]
    if packing == 'pieces':
        return b''.join(struct.pack('<H', len(p)) + p for p in map(_deflate, pieces))
    if packing == 'synced':
        return b''.join(_deflate(p, zlib.Z_SYNC_FLUSH) for p in pieces)
    assert packing == 'stored'
    return data


def _scramble(data):
    def one(i, b):
        b = b + i % 71 & 0xFF
        return (b << 2 & 0xFF | b >> 6) ^ 0xD5
    return bytes(one(i, b) for i, b in enumerate(data))


def make_set(files, version=6, packing='pieces', scramble=False, part_size=None):
    """{'data1.hdr': ..., 'data1.cab': ..., 'data2.cab': ...} with the given files.

    Each file is (folder, name, data), and can name its own packing as a
    fourth item: 'pieces' with their lengths in front, 'synced' as in the
    oldest sets, or 'stored'. With a part_size, files run on from one cabinet
    into the next. In version 6, data that came before becomes a link to it.
    Data of None leaves a record without a file.
    """
    part_header = 20 + (40 if version == 5 else 64)
    parts, runs, records, seen = [bytearray(part_header)], [[]], [], {}
    for i, (folder, name, data, *own) in enumerate(files):
        record = dict(flags=ABSENT, size=0, packed=0, offset=0, part=1, md5=bytes(16), link=None)
        if data is not None and version > 5 and data in seen:
            record = dict(records[seen[data]], link=seen[data])
        elif data is not None:
            seen[data] = i
            packing_here = own[0] if own else packing
            raw = _pack(data, packing_here)
            flags = 0 if packing_here == 'stored' else PACKED
            if scramble:
                raw, flags = _scramble(raw), flags | SCRAMBLED
            if part_size and len(parts[-1]) >= part_size:
                parts.append(bytearray(part_header))
                runs.append([])
            record.update(size=len(data), packed=len(raw), offset=len(parts[-1]), part=len(parts),
                          md5=hashlib.md5(data).digest())
            while True:
                here = raw[:part_size - len(parts[-1])] if part_size else raw
                runs[-1].append((i, len(parts[-1]), len(data) if flags & PACKED else len(here), len(here)))
                parts[-1] += here
                raw = raw[len(here):]
                if not raw:
                    break
                flags |= SPLIT
                parts.append(bytearray(part_header))
                runs.append([])
            record['flags'] = flags
        records.append(dict(record, folder=folder, name=name))

    # The file table: folder names, version 5's offsets of the records, the records, the text.
    folders = sorted({r['folder'] for r in records})
    head = 4 * len(folders) + (4 * len(records) if version == 5 else 0)
    record_size = 0x3A if version == 5 else 0x57
    text = bytearray()

    def text_offset(s):
        text.extend(s.encode() + b'\0')
        return head + record_size * len(records) + len(text) - len(s.encode()) - 1

    table = b''.join(struct.pack('<I', text_offset(f)) for f in folders)
    if version == 5:
        table += b''.join(struct.pack('<I', head + record_size * i) for i in range(len(records)))
    for r in records:
        name, folder = text_offset(r['name']), folders.index(r['folder'])
        if version == 5:
            table += struct.pack('<IHHHII20xI16s', name, folder, 0, r['flags'], r['size'], r['packed'],
                                 r['offset'], r['md5'])
        else:
            table += struct.pack('<HQQQ16s16xIH12xIIBH', r['flags'], r['size'], r['packed'], r['offset'],
                                 r['md5'], name, folder, r['link'] or 0, 0, r['link'] is not None, r['part'])
    table += text

    # The description, with one file group for unshield's command line.
    ours = 0x280
    group = ours + len(table)
    described = bytearray(ours)
    struct.pack_into('<I', described, 0x0C, ours)
    struct.pack_into('<II', described, 0x14, len(table), len(table))
    struct.pack_into('<I', described, 0x1C, len(folders))
    struct.pack_into('<II', described, 0x28, len(records), 4 * len(folders))
    struct.pack_into('<I', described, 0x3E, group)
    described += table + struct.pack('<III', group + 12, group + 16, 0) + b'All\0'
    described += struct.pack('<I%dxII' % (0x48 if version == 5 else 0x12), group + 12, 0, len(records) - 1)

    common = struct.pack('<III', 0x28635349, {5: 0x01005006, 6: 0x01006004}[version], 0)
    out = {'data1.hdr': (common + struct.pack('<II', 0x200, len(described))).ljust(0x200, b'\0') + described}
    for number, (part, here) in enumerate(zip(parts, runs), 1):
        none = (0 if version == 5 else 0x7FFFFFFF, 0, 0)
        numbers = [part_header, 0, here[0][0], here[-1][0]] if here else [part_header, 0, 0, 0]
        first, last = here[0][1:] if here else none, here[-1][1:] if len(here) > 1 else none
        for n in first + last:
            numbers += [n] if version == 5 else [n, 0]
        part[:part_header] = common + bytes(8) + struct.pack('<%dI' % len(numbers), *numbers)
        out['data%d.cab' % number] = bytes(part)
    return out
