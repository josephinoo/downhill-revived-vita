#!/usr/bin/env python3
"""Split a GCC gcov merge-stream (pgo.stream from port/vita/pgo.inc) into .gcda files.
Design reference: GCC gcov-io.h merge-stream layout (GCFN + GCDA records).
Usage: python3 port/vita/gcov_stream_split.py <pgo.stream> <outdir>
       python3 port/vita/gcov_stream_split.py --test
"""
import pathlib
import struct
import sys
import tempfile

GCFN = 0x6763666E
GCDA = 0x67636461


def split_stream(data: bytes, outdir: pathlib.Path) -> int:
    pos, count = 0, 0
    u32 = lambda p: struct.unpack_from("<I", data, p)[0]
    i32 = lambda p: struct.unpack_from("<i", data, p)[0]
    while pos + 8 <= len(data):
        if u32(pos) != GCFN:
            raise ValueError(f"expected GCFN at {pos}, got {u32(pos):#x}")
        pos += 8  # magic + version
        nbytes = u32(pos)
        pos += 4
        name = data[pos:pos + nbytes].split(b"\x00", 1)[0].decode().replace("\\", "/")
        pos += nbytes
        start = pos
        if u32(pos) != GCDA:
            raise ValueError(f"expected GCDA at {pos}, got {u32(pos):#x}")
        pos += 16  # magic, version, stamp, checksum
        while pos + 4 <= len(data) and u32(pos) != GCFN:
            if u32(pos) == 0:
                pos += 4
                break
            if pos + 8 > len(data):
                raise ValueError(f"truncated record at {pos}")
            length = i32(pos + 4)
            pos += 8 + (length if length > 0 else 0)
        dest = outdir / name.lstrip("/")
        dest.parent.mkdir(parents=True, exist_ok=True)
        dest.write_bytes(data[start:pos])
        count += 1
    if pos != len(data):
        raise ValueError(f"trailing bytes: parsed {pos} of {len(data)}")
    return count


def _self_test() -> None:
    name = b"profile-data/test.gcda\x00\x00"
    rec_payload = b"\x01\x02\x03\x04"
    gcda = struct.pack("<IIII", GCDA, 0x4235322A, 0x12345678, 0) + struct.pack("<Ii", 0x01000000, len(rec_payload)) + rec_payload + struct.pack("<I", 0)
    stream = struct.pack("<III", GCFN, 0x4235322A, len(name)) + name + gcda
    with tempfile.TemporaryDirectory() as tmp:
        out = pathlib.Path(tmp)
        assert split_stream(stream, out) == 1
        assert (out / "profile-data/test.gcda").read_bytes() == gcda
    print("gcov_stream_split: ok")


if __name__ == "__main__":
    if len(sys.argv) == 2 and sys.argv[1] == "--test":
        _self_test()
    elif len(sys.argv) == 3:
        n = split_stream(pathlib.Path(sys.argv[1]).read_bytes(), pathlib.Path(sys.argv[2]))
        print(f"gcov_stream_split: {n} files -> {sys.argv[2]}")
    else:
        sys.exit("usage: gcov_stream_split.py <pgo.stream> <outdir> | --test")
