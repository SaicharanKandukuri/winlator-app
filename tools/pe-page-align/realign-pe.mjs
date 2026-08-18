#!/usr/bin/env node

import fs from "node:fs";
import crypto from "node:crypto";

const PAGE_SIZE = 4096;

function fail(message) {
    throw new Error(message);
}

function align(value, alignment) {
    return Math.ceil(value / alignment) * alignment;
}

function readPe(buffer) {
    if (buffer.length < 0x40 || buffer.toString("ascii", 0, 2) !== "MZ") fail("Not a PE file: missing MZ header");

    const peOffset = buffer.readUInt32LE(0x3c);
    if (peOffset + 24 > buffer.length || buffer.toString("ascii", peOffset, peOffset + 4) !== "PE\0\0") {
        fail("Not a PE file: missing PE signature");
    }

    const coffOffset = peOffset + 4;
    const sectionCount = buffer.readUInt16LE(coffOffset + 2);
    const optionalSize = buffer.readUInt16LE(coffOffset + 16);
    const optionalOffset = coffOffset + 20;
    const optionalMagic = buffer.readUInt16LE(optionalOffset);
    const dataDirectoryOffset = optionalOffset + (optionalMagic === 0x20b ? 112 : optionalMagic === 0x10b ? 96 : -1);
    if (dataDirectoryOffset < optionalOffset) fail(`Unsupported optional-header magic 0x${optionalMagic.toString(16)}`);

    const sectionTableOffset = optionalOffset + optionalSize;
    if (sectionTableOffset + sectionCount * 40 > buffer.length) fail("Truncated PE section table");

    const sections = [];
    for (let index = 0; index < sectionCount; index++) {
        const headerOffset = sectionTableOffset + index * 40;
        const nul = buffer.indexOf(0, headerOffset);
        const nameEnd = nul >= headerOffset && nul < headerOffset + 8 ? nul : headerOffset + 8;
        sections.push({
            index,
            name: buffer.toString("ascii", headerOffset, nameEnd),
            headerOffset,
            virtualSize: buffer.readUInt32LE(headerOffset + 8),
            virtualAddress: buffer.readUInt32LE(headerOffset + 12),
            rawSize: buffer.readUInt32LE(headerOffset + 16),
            rawOffset: buffer.readUInt32LE(headerOffset + 20),
        });
    }

    return {
        peOffset,
        coffOffset,
        optionalOffset,
        optionalMagic,
        dataDirectoryOffset,
        sectionTableOffset,
        sectionCount,
        sections,
        fileAlignment: buffer.readUInt32LE(optionalOffset + 36),
        sizeOfHeaders: buffer.readUInt32LE(optionalOffset + 60),
        checksumOffset: optionalOffset + 64,
    };
}

function fileOffsetForRva(pe, rva, useNewLayout = false) {
    for (const section of pe.sections) {
        const span = Math.max(section.virtualSize, useNewLayout ? section.newRawSize : section.rawSize);
        if (rva >= section.virtualAddress && rva < section.virtualAddress + span) {
            const rawOffset = useNewLayout ? section.newRawOffset : section.rawOffset;
            return rawOffset + rva - section.virtualAddress;
        }
    }
    if (rva < pe.sizeOfHeaders) return rva;
    return null;
}

function translateFileOffset(pe, oldOffset, oldOverlayOffset, newOverlayOffset) {
    if (!oldOffset) return 0;
    for (const section of pe.sections) {
        if (oldOffset >= section.rawOffset && oldOffset < section.rawOffset + section.rawSize) {
            return section.newRawOffset + oldOffset - section.rawOffset;
        }
    }
    if (oldOffset >= oldOverlayOffset) return newOverlayOffset + oldOffset - oldOverlayOffset;
    return oldOffset;
}

function sha256(buffer) {
    return crypto.createHash("sha256").update(buffer).digest("hex");
}

function realign(input) {
    const pe = readPe(input);
    const rawSections = pe.sections.filter((section) => section.rawOffset && section.rawSize)
        .sort((left, right) => left.rawOffset - right.rawOffset);
    const oldOverlayOffset = rawSections.reduce(
        (end, section) => Math.max(end, section.rawOffset + section.rawSize),
        pe.sizeOfHeaders,
    );
    if (oldOverlayOffset > input.length) fail("A section extends beyond the input file");

    let cursor = align(Math.max(pe.sizeOfHeaders, pe.sectionTableOffset + pe.sectionCount * 40), PAGE_SIZE);
    for (const section of rawSections) {
        section.newRawOffset = cursor;
        section.newRawSize = align(section.rawSize, PAGE_SIZE);
        cursor += section.newRawSize;
    }
    for (const section of pe.sections) {
        if (!section.rawOffset || !section.rawSize) {
            section.newRawOffset = 0;
            section.newRawSize = 0;
        }
    }

    const newOverlayOffset = cursor;
    const output = Buffer.alloc(newOverlayOffset + input.length - oldOverlayOffset);
    input.copy(output, 0, 0, Math.min(input.length, pe.sizeOfHeaders));

    for (const section of rawSections) {
        input.copy(output, section.newRawOffset, section.rawOffset, section.rawOffset + section.rawSize);
        output.writeUInt32LE(section.newRawSize, section.headerOffset + 16);
        output.writeUInt32LE(section.newRawOffset, section.headerOffset + 20);
    }
    input.copy(output, newOverlayOffset, oldOverlayOffset);

    // Validate the byte-for-byte section copy before updating embedded file offsets
    // such as IMAGE_DEBUG_DIRECTORY.PointerToRawData inside .rdata.
    for (const section of rawSections) {
        const oldBytes = input.subarray(section.rawOffset, section.rawOffset + section.rawSize);
        const newBytes = output.subarray(section.newRawOffset, section.newRawOffset + section.rawSize);
        if (sha256(oldBytes) !== sha256(newBytes)) fail(`Section ${section.name} changed while copying`);
    }

    output.writeUInt32LE(PAGE_SIZE, pe.optionalOffset + 36);
    output.writeUInt32LE(align(pe.sizeOfHeaders, PAGE_SIZE), pe.optionalOffset + 60);
    output.writeUInt32LE(0, pe.checksumOffset);

    const symbolTableOffset = input.readUInt32LE(pe.coffOffset + 8);
    if (symbolTableOffset) {
        output.writeUInt32LE(
            translateFileOffset(pe, symbolTableOffset, oldOverlayOffset, newOverlayOffset),
            pe.coffOffset + 8,
        );
    }

    const securityDirectory = pe.dataDirectoryOffset + 4 * 8;
    const certificateOffset = input.readUInt32LE(securityDirectory);
    if (certificateOffset) {
        output.writeUInt32LE(
            translateFileOffset(pe, certificateOffset, oldOverlayOffset, newOverlayOffset),
            securityDirectory,
        );
    }

    const debugDirectory = pe.dataDirectoryOffset + 6 * 8;
    const debugRva = input.readUInt32LE(debugDirectory);
    const debugSize = input.readUInt32LE(debugDirectory + 4);
    const oldDebugOffset = fileOffsetForRva(pe, debugRva);
    const newDebugOffset = fileOffsetForRva(pe, debugRva, true);
    if (debugRva && debugSize && oldDebugOffset !== null && newDebugOffset !== null) {
        for (let offset = 0; offset + 28 <= debugSize; offset += 28) {
            const oldDataOffset = input.readUInt32LE(oldDebugOffset + offset + 24);
            if (!oldDataOffset) continue;
            output.writeUInt32LE(
                translateFileOffset(pe, oldDataOffset, oldOverlayOffset, newOverlayOffset),
                newDebugOffset + offset + 24,
            );
        }
    }

    const outputPe = readPe(output);
    for (const oldSection of pe.sections) {
        const newSection = outputPe.sections[oldSection.index];
        if (!oldSection.rawSize) continue;
        if (newSection.rawOffset % PAGE_SIZE || newSection.rawSize % PAGE_SIZE) {
            fail(`Output section ${newSection.name} is not page aligned`);
        }
    }

    const oldOverlay = input.subarray(oldOverlayOffset);
    const newOverlay = output.subarray(newOverlayOffset);
    if (sha256(oldOverlay) !== sha256(newOverlay)) fail("PE overlay changed while realigning");

    return { output, inputPe: pe, outputPe, oldOverlayOffset, newOverlayOffset };
}

function main() {
    const [, , inputPath, outputPath] = process.argv;
    if (!inputPath || !outputPath || inputPath === outputPath) {
        console.error("Usage: realign-pe.mjs <input.exe-or-dll> <output.exe-or-dll>");
        process.exit(2);
    }

    const input = fs.readFileSync(inputPath);
    const result = realign(input);
    fs.writeFileSync(outputPath, result.output);

    console.log(`Input alignment:  ${result.inputPe.fileAlignment} bytes`);
    console.log(`Output alignment: ${result.outputPe.fileAlignment} bytes`);
    console.log(`Input size:       ${input.length} bytes`);
    console.log(`Output size:      ${result.output.length} bytes`);
    console.log(`Sections checked: ${result.outputPe.sectionCount}`);
    console.log(`Overlay moved:    0x${result.oldOverlayOffset.toString(16)} -> 0x${result.newOverlayOffset.toString(16)}`);
}

main();
