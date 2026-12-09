#!/usr/bin/env python3
"""patch_lsfg_ringonly.py - LSFG optional (G6_LSFG_OPTIONAL=1): the backend without Lossless Scaling's chain when no DLL.

The motion-vector generator (mvfg.inc) only needs what surrounds LSFG's chain: the ring of three frame images the
worker copies the game's frames into, and the output images the present thread shows. Backend::CreateImagesOnly()
makes exactly those (the same formats, usage and host-visible memory the chain and Create() give them) and no shaders,
no chain, so no Lossless.dll is needed. FrameImage / FrameMapped / FrameView / FrameMappedAt use that ring when there is no chain;
Record() without a chain makes nothing but moves the ring on, as Advance() does.
Run on the staged copy after patch_lsfg_mvfg.py (setup.sh). Anchors must match exactly once.
"""
import os
import sys

STAGE = (os.environ.get("G6_STAGE") or "/tmp")
TAG = "ps5-mvfg ringonly"
S = STAGE + "/lsfg-src/"


def patch(name, subs):
    path = S + name
    text = open(path).read()
    if TAG in text:
        print(f"{path}: already patched")
        return
    for old, new in subs:
        n = text.count(old)
        if n != 1:
            sys.exit(f"FAIL {path}: anchor matched {n}x:\n{old[:200]}")
        text = text.replace(old, new)
    open(path, "w").write(text)
    print(f"{path}: patched")


patch("lsfg_backend.h", [
    ("\tconst std::string& Notes() const { return m_notes; }\n",
     "\t/* " + TAG + ": the frame ring and the output images only - no shaders, no chain (no Lossless.dll). For the\n"
     "\t * motion-vector generator, which records its own passes; Record() then makes nothing. */\n"
     "\tbool CreateImagesOnly(VkPhysicalDevice physical, VkDevice device, VmaAllocator allocator, u32 width, u32 height,\n"
     "\t\tVkFormat frame_format, std::string& error);\n"
     "\tconst std::string& Notes() const { return m_notes; }\n"),
    ("\tconst LsfgImage* Out(u32 g, u32 target) const;\n",
     "\tconst LsfgImage* Out(u32 g, u32 target) const;\n"
     "\tstd::unique_ptr<LsfgImage> m_ring[3]; /* " + TAG + " */\n"
     "\tLsfgImage* Ring(u64 count) const { return m_ring[count % 3].get(); }\n"),
])

patch("lsfg_backend.cpp", [
    ("void Backend::Destroy()\n{\n\tm_chain.reset();\n",
     "/* " + TAG + " */\n"
     "bool Backend::CreateImagesOnly(VkPhysicalDevice physical, VkDevice device, VmaAllocator allocator, u32 width, u32 height,\n"
     "\tVkFormat frame_format, std::string& error)\n"
     "{\n"
     "\tDestroy();\n"
     "\tm_device.physical = physical;\n"
     "\tm_device.device = device;\n"
     "\tm_device.allocator = allocator;\n"
     "\tm_device.error.clear();\n"
     "\tm_notes = \"frame ring + outputs only (no Lossless Scaling)\";\n"
     "\tconst VkExtent2D extent{width, height};\n"
     "\t/* as LsfgChain makes its input frames */\n"
     "\tfor (u32 i = 0; i < 3 && m_device.Ok(); ++i)\n"
     "\t\tm_ring[i] = std::make_unique<LsfgImage>(m_device, extent, frame_format,\n"
     "\t\t\tVK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |\n"
     "\t\t\t\tVK_IMAGE_USAGE_TRANSFER_DST_BIT, true);\n"
     "\t/* as Create() makes the outputs */\n"
     "\tfor (u32 t = 0; t < 2 && m_device.Ok(); ++t)\n"
     "\t\tfor (u32 g = 0; g < 2 && m_device.Ok(); ++g)\n"
     "\t\t{\n"
     "\t\t\tauto img = std::make_unique<LsfgImage>(m_device, extent, kOutputFormat,\n"
     "\t\t\t\tVK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |\n"
     "\t\t\t\t\tVK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, true);\n"
     "\t\t\tif (t == 0 && g == 0)\n"
     "\t\t\t\tm_output = std::move(img);\n"
     "\t\t\telse\n"
     "\t\t\t\tm_outs[t][g] = std::move(img);\n"
     "\t\t}\n"
     "\tif (!m_device.Ok())\n"
     "\t{\n"
     "\t\terror = m_device.error;\n"
     "\t\tDestroy();\n"
     "\t\treturn false;\n"
     "\t}\n"
     "\tm_width = width;\n"
     "\tm_height = height;\n"
     "\tm_count = 0;\n"
     "\treturn true;\n"
     "}\n"
     "\n"
     "void Backend::Destroy()\n{\n\tm_chain.reset();\n"
     "\tfor (auto& r : m_ring)\n"
     "\t\tr.reset();\n"),
    ("\treturn m_chain ? m_chain->Input(m_count).Handle() : VK_NULL_HANDLE;\n",
     "\treturn m_chain ? m_chain->Input(m_count).Handle() : (Ring(m_count) ? Ring(m_count)->Handle() : VK_NULL_HANDLE);\n"),
    ("\treturn m_chain ? m_chain->Input(index).Handle() : VK_NULL_HANDLE;\n",
     "\treturn m_chain ? m_chain->Input(index).Handle() : (Ring(index) ? Ring(index)->Handle() : VK_NULL_HANDLE);\n"),
    ("\treturn m_chain ? m_chain->Input(m_count).Mapped() : nullptr;\n",
     "\treturn m_chain ? m_chain->Input(m_count).Mapped() : (Ring(m_count) ? Ring(m_count)->Mapped() : nullptr);\n"),
    ("\treturn m_chain ? m_chain->Input(count).View() : VK_NULL_HANDLE;\n",
     "\treturn m_chain ? m_chain->Input(count).View() : (Ring(count) ? Ring(count)->View() : VK_NULL_HANDLE);\n"),
    # FrameMappedAt (patch_lsfg_mvfg.py): post_rcas_ring_slot and lsfg_hdr find the ring images by their mapping
    ("\treturn m_chain ? m_chain->Input(count).Mapped() : nullptr;\n",
     "\treturn m_chain ? m_chain->Input(count).Mapped() : (Ring(count) ? Ring(count)->Mapped() : nullptr);\n"),
    # Record() without a chain: no frames made, but the ring moves on as with Advance(), so the next frame is copied
    # into the next ring image (as with LSFG)
    ("bool Backend::Record(VkCommandBuffer cmd, u32 gens, u32 target)\n{\n\tif (!m_chain)\n\t\treturn false;\n",
     "bool Backend::Record(VkCommandBuffer cmd, u32 gens, u32 target)\n{\n\tif (!m_chain)\n\t{\n"
     "\t\tif (Ring(m_count))\n\t\t\tAdvance();\n\t\treturn false;\n\t}\n"),
])
