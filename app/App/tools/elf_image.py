"""只读解析 ARM ELF32 小端段/节/符号，定位可原位回填的元数据。"""
import struct

APP_BASE, APP_END, META_BASE, FLASH_END = 0x08004000, 0x0800FC00, 0x0800FC00, 0x08010000
STANDALONE_END = 0x0800F800


class ElfImage:
    def __init__(self, data, layout="iap"):
        self.data = data
        if layout not in ("iap", "standalone"): raise ValueError("Unknown image layout")
        self.base = APP_BASE if layout == "iap" else 0x08000000
        self.end = APP_END if layout == "iap" else STANDALONE_END
        load_end = FLASH_END if layout == "iap" else self.end
        if len(data) < 52 or data[:7] != b"\x7fELF\x01\x01\x01":
            raise ValueError("Expected little-endian ELF32")
        h = struct.unpack_from("<16sHHIIIIIHHHHHH", data)
        if h[2] != 40 or h[9] != 32 or h[11] != 40:
            raise ValueError("Expected standard ARM ELF tables")
        self.segments = [self.unpack("<8I", h[5] + i * 32) for i in range(h[10])]
        self.sections = [self.unpack("<10I", h[6] + i * 40) for i in range(h[12])]
        self.flash = []
        for p in self.segments:
            kind, offset, _, address, size, _, _, _ = p
            if kind == 1 and size:
                if not self.base <= address < load_end or size > load_end - address:
                    raise ValueError(f"Load segment outside App/metadata: {address:08X}")
                self.slice(offset, size)
                if address < self.end and address + size > self.end:
                    raise ValueError("App segment crosses metadata boundary")
                self.flash.append((address, offset, size))
        if not self.flash:
            raise ValueError("No flash load segments")
        ranges = sorted((a, a+n) for a, _, n in self.flash)
        if any(ranges[i][0] < ranges[i-1][1] for i in range(1, len(ranges))):
            raise ValueError("Overlapping Flash segments")

    def slice(self, offset, size):
        if offset < 0 or size < 0 or offset > len(self.data) or size > len(self.data) - offset:
            raise ValueError("Truncated ELF data")
        return self.data[offset:offset+size]

    def unpack(self, fmt, offset):
        return struct.unpack(fmt, self.slice(offset, struct.calcsize(fmt)))

    def app_bytes(self):
        parts = [(a, o, n) for a, o, n in self.flash if a < self.end]
        if not parts or min(a for a, _, _ in parts) != self.base:
            raise ValueError(f"App vector table not at {self.base:08X}")
        end = max(a+n for a, _, n in parts)
        image = bytearray(b"\xff" * (end - self.base))
        for address, offset, size in parts:
            image[address-self.base:address-self.base+size] = self.slice(offset, size)
        return bytes(image)

    def metadata_offset(self):
        candidates = [s for s in self.sections if s[1] == 1 and s[3] == META_BASE and s[5] == 36]
        if len(candidates) != 1:
            raise ValueError("Expected one 36-byte metadata PROGBITS region")
        s = candidates[0]
        self.slice(s[4], 36)
        if not any(a == META_BASE and o == s[4] and n == 36 for a, o, n in self.flash):
            raise ValueError("Metadata section is not its own load segment")
        return s[4]

    def version(self):
        found = []
        for section in self.sections:
            if section[1] != 2:
                continue
            if section[6] >= len(self.sections) or section[9] != 16:
                raise ValueError("Invalid ELF symbol table")
            strings = self.sections[section[6]]
            names = self.slice(strings[4], strings[5])
            for off in range(section[4], section[4] + section[5], 16):
                name, address, size, _, _, index = self.unpack("<IIIBBH", off)
                if name >= len(names):
                    raise ValueError("Invalid symbol name")
                if names[name:].split(b"\0", 1)[0] == b"App_firmwareVersion":
                    if size != 4 or index >= len(self.sections):
                        raise ValueError("Invalid firmware version symbol")
                    s = self.sections[index]
                    if s[1] != 1 or not s[3] <= address <= s[3] + s[5] - 4:
                        raise ValueError("Version is not a stored constant")
                    found.append(self.unpack("<I", s[4] + address - s[3])[0])
        if len(found) != 1:
            raise ValueError("Expected one App_firmwareVersion symbol")
        return found[0]


def intel_hex(parts):
    def record(address, kind, data):
        body = bytes([len(data), address >> 8, address & 255, kind]) + data
        return ":" + (body + bytes([-sum(body) & 255])).hex().upper()
    lines, upper = [], None
    for address, data in sorted(parts):
        for offset in range(0, len(data), 16):
            current = address + offset
            if current >> 16 != upper:
                upper = current >> 16
                lines.append(record(0, 4, upper.to_bytes(2, "big")))
            lines.append(record(current & 65535, 0, data[offset:offset+16]))
    return "\n".join(lines + [":00000001FF"]) + "\n"
