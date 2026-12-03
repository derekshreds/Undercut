#pragma once

#include <juce_core/juce_core.h>
#include <set>
#include <vector>

namespace studio::lyria
{
constexpr int maxImageReferences = 10;
constexpr int maxImageReferenceBytes = 1024 * 1024;
constexpr int maxImageReferenceEdge = 1600;
inline constexpr auto imageReferenceMime = "image/jpeg";

struct ImageReference
{
    juce::String name, sha256;
    int bytes = 0, width = 0, height = 0;
};

inline juce::String imageReferencePath(const ImageReference& image)
{
    return "Sources/Generations/Images/" + image.sha256 + ".jpg";
}

inline bool validImageReference(const ImageReference& image)
{
    return image.name.isNotEmpty() && image.name.length() <= 120 && !image.name.containsAnyOf("\r\n\t") &&
           image.sha256.length() == 64 && image.sha256.containsOnly("0123456789abcdef") &&
           image.bytes > 0 && image.bytes <= maxImageReferenceBytes &&
           image.width > 0 && image.width <= maxImageReferenceEdge &&
           image.height > 0 && image.height <= maxImageReferenceEdge;
}

inline juce::Result validateImageReferences(const std::vector<ImageReference>& images)
{
    if (images.size() > maxImageReferences)
        return juce::Result::fail("Lyria accepts up to 10 images per brief.");
    std::set<juce::String> digests;
    for (const auto& image : images)
        if (!validImageReference(image) || !digests.insert(image.sha256).second)
            return juce::Result::fail("Review the brief's image references before generating.");
    return juce::Result::ok();
}

inline juce::Result decodeImageReferences(const juce::var& brief, std::vector<ImageReference>& out)
{
    const auto* metadata = brief.getDynamicObject();
    if (!metadata || !metadata->hasProperty("images"))
    {
        out.clear();
        return juce::Result::ok();
    }
    const auto value = brief["images"];
    const auto* rows = value.getArray();
    if (!rows || rows->size() > maxImageReferences)
        return juce::Result::fail("Invalid image references in the saved brief.");
    std::vector<ImageReference> images;
    for (const auto& row : *rows)
    {
        if (!row["name"].isString() || !row["sha256"].isString() || row["mime"].toString() != imageReferenceMime ||
            !row["bytes"].isInt() || !row["width"].isInt() || !row["height"].isInt())
            return juce::Result::fail("Invalid image metadata in the saved brief.");
        images.push_back({row["name"].toString(), row["sha256"].toString(), int(row["bytes"]),
                          int(row["width"]), int(row["height"])});
    }
    if (auto result = validateImageReferences(images); result.failed()) return result;
    out = std::move(images);
    return juce::Result::ok();
}
} // namespace studio::lyria
