import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import { encodeAtagV3 } from "../audio/audio_direct_atag.mjs";

function decode(data) {
    if (data.length < 24 || data.length > 512 || data.readUInt32BE(0) !== 0x4d4c0300) return null;
    const sequence = data.readUInt32LE(4);
    if (!sequence) return null;
    const tags = new Map();
    for (let offset = 24; offset < data.length;) {
        if (data.length - offset < 2) return null;
        const id = data[offset++];
        const length = data[offset++];
        if (data.length - offset < length) return null;
        if (id >= 1 && id <= 3) {
            if (tags.has(id) || length !== (id === 3 ? 3 : 1)) return null;
            tags.set(id, [...data.subarray(offset, offset + length)]);
        } else if (!(id & 0x80)) return null;
        offset += length;
    }
    if (!tags.size && data.length !== 24) return null;
    return [sequence, data.subarray(8, 24).toString("hex"), tags];
}

const token = "00112233445566778899aabbccddeeff";
for (const line of readFileSync(new URL("./vectors_v3.txt", import.meta.url), "utf8").trim().split(/\r?\n/)) {
    const [name, maskText, hex] = line.split(" ");
    const mask = Number(maskText);
    const packet = Buffer.from(hex, "hex");
    const tags = new Map([[1, [120]], [2, [160]], [3, [255, 128, 0]]]
        .filter(([id]) => mask & (1 << (id - 1))));
    assert.deepEqual(decode(packet), mask >= 0 ? [packet.readUInt32LE(4), packet.subarray(8,24).toString("hex"), name === "optional" ? new Map([[3,[0,128,255]]]) : tags] : null, name);
    if (name.startsWith("snapshot_")) {
        assert.equal(packet.length, 24 + [...tags.values()].reduce((sum, value) => sum + 2 + value.length, 0));
        const encoded = encodeAtagV3(Buffer.from(token, "hex"), 1,
            { speed: 120, brightness: 160, color: { r: 255, g: 128, b: 0 } }, mask);
        assert.equal(Buffer.from(encoded).toString("hex"), hex);
    }
}
console.log("ATAG v3 JavaScript vectors PASS");
