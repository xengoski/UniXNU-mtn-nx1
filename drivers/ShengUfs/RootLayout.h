// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
// Shared production parser. Requires hostRead4k, SHA256, diagnostics and C memory primitives.
// ---- LUN 0 GPT and the root-image manifest -------------------------------------------------
struct RootWindow {
  char name[32];
  uint64_t offset;   // bytes from the start of the userdata partition
  uint64_t size;     // bytes
  uint8_t sha256[32];
};

struct RootLayout {
  uint64_t userdataFirst, userdataLast;   // 4096-byte LBAs on LUN 0
  uint64_t imageBytes;                    // size of the flashed root image from the manifest (0 when none)
  uint64_t gptEntriesLba;                 // GPT facts recorded for the persistent store's before/after comparison
  uint32_t gptHeaderCrc, gptEntriesCrc, gptEntryCount;
  uint32_t windows;
  RootWindow window[4];
  uint32_t objects;                       // version 2: data the kernel reads itself (policy tables, firmware)
  RootWindow object[4];
  uint32_t manifestStatus;                // 0 ok, 1 no manifest magic, 2 bad version/count, 3 hash, 4 bounds, 5 names, 6 overlap, 7 attributes
  uint32_t magic0, magic1;                // first 8 bytes of the partition's first block
  uint32_t ext4Magic;                     // 16 bits at byte 1080 of the partition (0xef53 on Linux ext4)
  uint32_t ext4Blocks;                    // s_blocks_count_lo at byte 1028
};

static uint8_t gScratch[kDataMax];

static uint32_t le32 (const uint8_t *at)
{
  return uint32_t (at[0]) | (uint32_t (at[1]) << 8) | (uint32_t (at[2]) << 16) | (uint32_t (at[3]) << 24);
}

static uint64_t le64 (const uint8_t *at)
{
  return uint64_t (le32 (at)) | (uint64_t (le32 (at + 4)) << 32);
}

// GPT uses the reflected IEEE CRC32 polynomial. The header CRC field is zero
// during its own checksum; array CRC covers exactly count * entrySize bytes.
static uint32_t rootCrc32 (const uint8_t *data, size_t bytes, bool header = false)
{
  uint32_t crc = 0xffffffffU;
  for (size_t i = 0; i < bytes; ++i) {
    crc ^= header && i >= 16 && i < 20 ? 0 : data[i];
    for (unsigned bit = 0; bit < 8; ++bit)
      crc = (crc >> 1) ^ (0xedb88320U & (0U - (crc & 1)));
  }
  return ~crc;
}

static bool rootEntryUsed (const uint8_t *entry)
{
  uint8_t used = 0;
  for (unsigned i = 0; i < 16; ++i) used |= entry[i];
  return used != 0;
}

// Find the partition named "userdata" in LUN 0's primary GPT (4096-byte sectors), then read the
// manifest at its first block. Read-only. Returns false only if the GPT itself is unusable.
static bool findRootLayout (RootLayout *layout, const char **why)
{
  gRootDiagnostic.stage = "GPT header";
  bzero (layout, sizeof (*layout));
  if (hostRead4k (0, 1, 1, gScratch) != kIOReturnSuccess) {
    *why = "GPT header read";
    return false;
  }
  if (le32 (gScratch) != 0x20494645U || le32 (gScratch + 4) != 0x54524150U || le32 (gScratch + 84) != 128) {
    *why = "GPT header";
    return false;
  }
  uint32_t headerBytes = le32 (gScratch + 12);
  if (le32 (gScratch + 8) != 0x00010000 || headerBytes < 92 || headerBytes > 4096 ||
      le32 (gScratch + 20) || le64 (gScratch + 24) != 1 ||
      rootCrc32 (gScratch, headerBytes, true) != le32 (gScratch + 16)) {
    *why = "GPT header CRC/revision";
    return false;
  }
  uint64_t backup = le64 (gScratch + 32), first = le64 (gScratch + 40), last = le64 (gScratch + 48);
  uint32_t entriesCrc = le32 (gScratch + 88);
  uint64_t entriesLba = le64 (gScratch + 72);
  uint32_t count = le32 (gScratch + 80);
  layout->gptHeaderCrc = le32 (gScratch + 16);
  layout->gptEntriesCrc = entriesCrc;
  layout->gptEntriesLba = entriesLba;
  layout->gptEntryCount = count;
  if (entriesLba < 2 || entriesLba > 64 || !count || count > 128) {
    *why = "GPT geometry";
    return false;
  }
  uint32_t blocks = (count * 128 + 4095) / 4096;
  // This path uses READ(10), so reject geometry beyond its actual LBA range.
  if (first < entriesLba + blocks || last < first || backup <= last || backup > UINT32_MAX ||
      backup - last <= blocks) {
    *why = "GPT usable range";
    return false;
  }
  gRootDiagnostic.stage = "GPT entries";
  if (hostRead4k (0, entriesLba, blocks, gScratch) != kIOReturnSuccess) {
    *why = "GPT entries read";
    return false;
  }
  if (rootCrc32 (gScratch, count * 128) != entriesCrc) {
    *why = "GPT entries CRC";
    return false;
  }
  static const char wanted[] = "userdata";
  bool found = false;
  for (uint32_t index = 0; index < count; index++) {
    const uint8_t *entry = gScratch + index * 128;
    if (!rootEntryUsed (entry)) continue;
    uint64_t entryFirst = le64 (entry + 32), entryLast = le64 (entry + 40);
    if (entryFirst < first || entryLast < entryFirst || entryLast > last) {
      *why = "GPT partition bounds";
      return false;
    }
    for (uint32_t prior = 0; prior < index; ++prior) {
      const uint8_t *other = gScratch + prior * 128;
      if (rootEntryUsed (other) && entryFirst <= le64 (other + 40) && le64 (other + 32) <= entryLast) {
        *why = "GPT partition overlap";
        return false;
      }
    }
    bool match = true;
    for (unsigned c = 0; c < sizeof (wanted); c++) {
      if (entry[56 + 2 * c] != static_cast<uint8_t> (wanted[c]) || entry[57 + 2 * c] != 0) {
        match = false;
        break;
      }
    }
    if (match) {
      if (found) {
        *why = "duplicate userdata partition";
        return false;
      }
      layout->userdataFirst = le64 (entry + 32);
      layout->userdataLast = le64 (entry + 40);
      found = true;
    }
  }
  if (!found || layout->userdataLast < layout->userdataFirst) {
    *why = "no userdata partition";
    return false;
  }
  gRootDiagnostic.first = layout->userdataFirst;
  gRootDiagnostic.last = layout->userdataLast;
  gRootDiagnostic.stage = "root manifest";
  // Optional Path A mode: native-ufs-ice=1 reads an un-FBE pinned file inside Android dm-default-key
  // userdata using EXTMAP01 extents (/chosen/unixnu-root-extents or native-ufs-offset=<rel>) and live
  // UFS inline crypto (CE=1, CCI=keyslot, DUN=phys_rel_lba). All UFS writes are hard-locked off.
  uint32_t iceMode = 0;
  PE_parse_boot_argn ("native-ufs-ice", &iceMode, sizeof (iceMode));
  if (iceMode != 0) {
    gIceReadOnlyLock = true;
    uint64_t partBlocks = layout->userdataLast - layout->userdataFirst + 1;
    uint32_t cciHint = 0xffffffffU;
    uint32_t count = 0;
    IceExtentEntry *entries = nullptr;
    uint64_t totalBlocks = 0;
    if (IORegistryEntry *chosen = IORegistryEntry::fromPath ("/chosen", gIODTPlane)) {
      if (OSData *data = OSDynamicCast (OSData, chosen->getProperty ("unixnu-root-extents"))) {
        const uint8_t *raw = static_cast<const uint8_t *> (data->getBytesNoCopy ());
        uint32_t len = data->getLength ();
        if (raw && len >= 16 && memcmp (raw, "EXTMAP01", 8) == 0) {
          uint32_t n = le32 (raw + 8);
          cciHint = le32 (raw + 12);
          if (n > 0 && n <= kMaxIceExtents && len == 16U + n * 24U) {
            entries = static_cast<IceExtentEntry *> (IOMalloc (n * sizeof (IceExtentEntry)));
            if (entries) {
              bool valid = true;
              uint64_t expectedLogical = 0;
              for (uint32_t i = 0; i < n; ++i) {
                const uint8_t *ent = raw + 16 + i * 24;
                uint64_t llba = le64 (ent + 0), prlba = le64 (ent + 8), blks = le64 (ent + 16);
                if (!blks || llba != expectedLogical || prlba >= partBlocks || blks > partBlocks - prlba) {
                  valid = false;
                  break;
                }
                entries[i] = { llba, prlba, blks };
                expectedLogical += blks;
              }
              if (valid) {
                count = n;
                totalBlocks = expectedLogical;
              } else {
                IOFree (entries, n * sizeof (IceExtentEntry));
                entries = nullptr;
              }
            }
          }
        }
      }
      chosen->release ();
    }
    if (!entries) {
      uint64_t relOffset = 0;
      if (PE_parse_boot_argn ("native-ufs-offset", &relOffset, sizeof (relOffset)) && relOffset < partBlocks) {
        entries = static_cast<IceExtentEntry *> (IOMalloc (sizeof (IceExtentEntry)));
        if (entries) {
          entries[0] = { 0, relOffset, partBlocks - relOffset };
          count = 1;
          totalBlocks = partBlocks - relOffset;
        }
      }
    }
    if (!entries || !count) {
      *why = "ICE extent map missing or invalid";
      return false;
    }
    uint32_t forcedCci = 0xffffffffU;
    if (PE_parse_boot_argn ("native-ufs-cci", &forcedCci, sizeof (forcedCci)) && forcedCci < 32) {
      cciHint = forcedCci;
    }
    uint8_t candidates[33];
    unsigned nCand = 0;
    if (cciHint < 32) candidates[nCand++] = static_cast<uint8_t> (cciHint);
    for (uint32_t s = 0; s < 32; ++s) {
      if (s != cciHint) candidates[nCand++] = static_cast<uint8_t> (s);
    }
    bool foundKey = false;
    uint8_t matchedCci = 0;
    uint64_t probeRel = entries[0].phys_rel_lba;
    uint64_t probeLba = layout->userdataFirst + probeRel;
    for (unsigned i = 0; i < nCand; ++i) {
      UfsCrypto crypto = { true, candidates[i], probeRel };
      IOReturn prc = hostRead4kRaw (0, probeLba, 1, gScratch, &crypto, true);
      if (prc != kIOReturnSuccess) {
        if (gHost.poisoned) break;
        continue;
      }
      if (le32 (gScratch) == 0x474e4853U && le32 (gScratch + 4) == 0x544f4f52U) {
        SHA256_CTX ctx;
        uint8_t digest[32];
        SHA256_Init (&ctx);
        SHA256_Update (&ctx, gScratch, 4064);
        SHA256_Final (digest, &ctx);
        if (memcmp (digest, gScratch + 4064, 32) == 0) {
          foundKey = true;
          matchedCci = candidates[i];
          break;
        }
      }
    }
    if (!foundKey) {
      IOFree (entries, count * sizeof (IceExtentEntry));
      *why = "ICE keyslot probe failed";
      return false;
    }
    if (gIceExtents.entries) {
      IOFree (gIceExtents.entries, gIceExtents.count * sizeof (IceExtentEntry));
    }
    gIceExtents = { true, matchedCci, count, layout->userdataFirst, totalBlocks, entries };
    IOLog ("NativeUfs: ICE keyslot %u verified against SHNGROOT (%u extents, %llu blocks, READ-ONLY locked)\n",
           matchedCci, count, totalBlocks);
  }
  // First block of the partition: manifest if the root image was flashed (or via ICE extent map), ext4 otherwise.
  if (hostRead4k (0, layout->userdataFirst, 1, gScratch) != kIOReturnSuccess) {
    *why = "userdata first block read";
    return false;
  }
  layout->magic0 = le32 (gScratch);
  layout->magic1 = le32 (gScratch + 4);
  layout->ext4Magic = uint32_t (gScratch[1080]) | (uint32_t (gScratch[1081]) << 8);
  layout->ext4Blocks = le32 (gScratch + 1028);
  layout->manifestStatus = 1;
  if (layout->magic0 == 0x474e4853U && layout->magic1 == 0x544f4f52U) {        // "SHNGROOT"
    uint32_t version = le32 (gScratch + 8), n = le32 (gScratch + 12);
    uint64_t imageBytes = le64 (gScratch + 16);
    layout->manifestStatus = 2;
    // Version 1 holds windows only. Version 2 adds data objects (flags 3, 4096-byte blocks), which are read
    // by the kernel and never published as block devices; a version 1 parser refuses such a manifest.
    if ((version == 1 && n && n <= 4) || (version == 2 && n && n <= 8)) {
      SHA256_CTX context;
      uint8_t digest[32];
      SHA256_Init (&context);
      SHA256_Update (&context, gScratch, 4064);
      SHA256_Final (digest, &context);
      layout->manifestStatus = 3;
      if (memcmp (digest, gScratch + 4064, 32) == 0) {
        uint64_t partitionBytes = (layout->userdataLast - layout->userdataFirst + 1) * 4096ULL;
        layout->manifestStatus = 4;
        bool bounds = imageBytes >= 4096 && !(imageBytes & 4095) && imageBytes <= partitionBytes;
        for (uint32_t index = 0; index < n && bounds; index++) {
          const uint8_t *entry = gScratch + 24 + 128 * index;
          uint64_t offset = le64 (entry + 32), size = le64 (entry + 40);
          const bool isWindow = le32 (entry + 48) == 512 && le32 (entry + 52) == 1;
          const bool isObject = version == 2 && le32 (entry + 48) == 4096 && le32 (entry + 52) == 3;
          if ((offset & 4095) || offset < 4096 || (isWindow && (size & 511)) || !size || offset >= imageBytes ||
              size > imageBytes - offset || ((size + 4095) & ~4095ULL) > imageBytes - offset) {
            bounds = false;
            break;
          }
          if ((!isWindow && !isObject) || (isWindow && layout->windows == 4) || (isObject && layout->objects == 4)) {
            layout->manifestStatus = 7; bounds = false; break;
          }
          unsigned length = 0;
          while (length < 32 && entry[length] >= 0x20 && entry[length] <= 0x7e) ++length;
          if (!length || length == 32 || entry[length] != 0) {
            layout->manifestStatus = 5; bounds = false; break;
          }
          for (uint32_t prior = 0; prior < layout->windows + layout->objects; ++prior) {
            const RootWindow &other = prior < layout->windows ? layout->window[prior] : layout->object[prior - layout->windows];
            if (!strcmp (reinterpret_cast<const char *> (entry), other.name)) {
              layout->manifestStatus = 5; bounds = false; break;
            }
            // Include the final sector padding that a physical 4K read fetches.
            if (offset < other.offset + ((other.size + 4095) & ~4095ULL) &&
                other.offset < offset + ((size + 4095) & ~4095ULL)) {
              layout->manifestStatus = 6; bounds = false; break;
            }
          }
          if (!bounds) break;
          RootWindow &slot = isWindow ? layout->window[layout->windows++] : layout->object[layout->objects++];
          memcpy (slot.name, entry, 32);
          slot.name[31] = 0;
          slot.offset = offset;
          slot.size = size;
          memcpy (slot.sha256, entry + 56, 32);
        }
        if (bounds && !layout->windows) {
          layout->manifestStatus = 7;
          bounds = false;
        }
        if (bounds) {
          layout->imageBytes = imageBytes;
          layout->manifestStatus = 0;
        } else {
          layout->windows = layout->objects = 0;
        }
      }
    }
  }
  gRootDiagnostic.magic0 = layout->magic0;
  gRootDiagnostic.magic1 = layout->magic1;
  gRootDiagnostic.manifest = layout->manifestStatus;
  gRootDiagnostic.windows = layout->windows;
  return true;
}
