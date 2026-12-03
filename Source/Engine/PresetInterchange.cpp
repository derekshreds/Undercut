#include "PresetInterchange.h"
#include "Meridian.h"
#include "../../Plugins/VectorMorph.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <set>

namespace studio::presets
{
namespace
{
using namespace juce;
struct Device
{
    const char *id, *name, *cid, *root;
};
// These are the persistent Audio Module Class FUID strings from each VST3's moduleinfo.json. They
// derive from PLUGIN_MANUFACTURER_CODE (SgHs) in Plugins/CMakeLists.txt and must change with it.
// The controller FUID and JUCE's 32-bit discovery hash are different IDs.
constexpr Device devices[]{
    {"meridian","Meridian","ABCDEF019182FAEB536748734D657231","Meridian"},
    {"tide-rider","Tide Rider","ABCDEF019182FAEB5367487354696431","TideRider"},
    {"parallax", "Parallax", "ABCDEF019182FAEB5367487350617231", "Parallax"},
    {"synth", "Ember Synth", "ABCDEF019182FAEB53674873456D6231", "EmberSynth"},
    {"pad", "Drift Pad", "ABCDEF019182FAEB5367487344726631", "DriftPad"},
    {"eq", "Contour EQ", "ABCDEF019182FAEB53674873436E7131", "ContourEQ"},
    {"compressor", "Press Compressor", "ABCDEF019182FAEB5367487350727331", "PressCompressor"},
    {"limiter", "Beacon Limiter", "ABCDEF019182FAEB5367487342636E31", "BeaconLimiter"},
    {"multiband", "Prism Multiband", "ABCDEF019182FAEB53674873506D6231", "PrismMultiband"},
    {"spectral-eq", "Spectral EQ", "ABCDEF019182FAEB5367487353706531", "SpectralEQ"},
    {"reverb", "Halo Reverb", "ABCDEF019182FAEB5367487348616C31", "HaloReverb"},
    {"echo", "Echo Delay", "ABCDEF019182FAEB5367487345636831", "EchoDelayState"},
    {"chorus", "Orbit Chorus", "ABCDEF019182FAEB536748734F726231", "OrbitChorus"},
    {"flanger", "Sweep Flanger", "ABCDEF019182FAEB53674873466C6731", "SweepFlanger"},
    {"crusher", "Grain Crusher", "ABCDEF019182FAEB5367487347726E31", "GrainCrusher"},
    {"saturator", "Alloy Saturator", "ABCDEF019182FAEB53674873416C6F31", "AlloySaturator"},
    {"pulse-duck", "Pulse Duck", "ABCDEF019182FAEB53674873506C7331", "PulseDuck"},
    {"transient", "Crest Transient", "ABCDEF019182FAEB5367487343727331", "CrestTransient"},
    {"pendulum", "Pendulum Pan", "ABCDEF019182FAEB5367487350656E31", "PendulumPan"},
    {"vector", "Vector Poly", "ABCDEF019182FAEB5367487356656331", "VECTORPOLY"}};
const Device *nativeDevice(const String &id, const AudioProcessor &processor)
{
    const auto key = id.startsWith("builtin:") ? id.substring(8) : id;
    for (const auto &d : devices)
        if (key == d.id && processor.getName() == d.name)
            return &d;
    return nullptr;
}
const Device *classDevice(const String &classID)
{
    for (const auto &d : devices)
        if (classID.equalsIgnoreCase(d.cid))
            return &d;
    return nullptr;
}
constexpr size_t headerBytes = 48, entryBytes = 20, maxEntries = 128, maxNativeStateBytes = 4u * 1024u * 1024u;
constexpr char wrapperMarker[] = "JUCEPrivateData";
struct PresetView
{
    String cid;
    const unsigned char *component = nullptr;
    size_t componentBytes = 0;
};
Result invalid(const String &why) { return Result::fail("Invalid VST3 preset: " + why); }
uint32_t read32(const unsigned char *p)
{
    uint32_t v;
    std::memcpy(&v, p, sizeof(v));
    return ByteOrder::swapIfBigEndian(v);
}
uint64_t read64(const unsigned char *p)
{
    uint64_t v;
    std::memcpy(&v, p, sizeof(v));
    return ByteOrder::swapIfBigEndian(v);
}

Result parse(const MemoryBlock &file, PresetView &result)
{
    const auto bytes = file.getSize();
    const auto *data = static_cast<const unsigned char *>(file.getData());
    if (bytes > maxPresetBytes)
        return invalid("file exceeds the 64 MiB limit.");
    if (bytes < headerBytes + 8 || std::memcmp(data, "VST3", 4) != 0 || read32(data + 4) != 1)
        return invalid("expected a version 1 VST3 header.");
    for (size_t i = 8; i < 40; ++i)
    {
        auto c = data[i];
        if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'F') || (c >= 'a' && c <= 'f')))
            return invalid("invalid component class ID.");
    }
    const auto offset = read64(data + 40);
    if (offset < headerBytes || offset > bytes - 8 || std::memcmp(data + offset, "List", 4) != 0)
        return invalid("chunk directory is out of bounds or missing.");
    const auto count = read32(data + offset + 4);
    if (count == 0 || count > maxEntries || bytes - offset - 8 != count * entryBytes)
        return invalid("invalid chunk directory length.");
    struct Chunk
    {
        uint32_t id;
        size_t start, end;
    };
    std::array<Chunk, maxEntries> seen{};
    bool hasPayload = false;
    for (unsigned i = 0; i < count; ++i)
    {
        const auto *item = data + offset + 8 + i * entryBytes;
        const auto start = read64(item + 4), length = read64(item + 12);
        if (start < headerBytes || start > offset || length > offset - start)
            return invalid("chunk lies outside the data area.");
        const Chunk chunk{read32(item), (size_t)start, (size_t)(start + length)};
        for (unsigned j = 0; j < i; ++j)
        {
            const auto &previous = seen[j];
            if (chunk.id == previous.id)
                return invalid("duplicate chunk ID.");
            if (chunk.start < chunk.end && previous.start < previous.end && chunk.start < previous.end &&
                previous.start < chunk.end)
                return invalid("overlapping chunks.");
        }
        seen[i] = chunk;
        if (std::memcmp(item, "Comp", 4) == 0)
        {
            result.component = data + chunk.start;
            result.componentBytes = (size_t)length;
            hasPayload |= length != 0;
        }
        if (std::memcmp(item, "Cont", 4) == 0)
            hasPayload |= length != 0;
    }
    if (!result.component || !hasPayload)
        return invalid("no component/controller state.");
    result.cid = String::fromUTF8(reinterpret_cast<const char *>(data + 8), 32).toUpperCase();
    return Result::ok();
}

MemoryBlock wrapperProperties(bool bypass)
{
    ValueTree state(wrapperMarker);
    state.setProperty("Bypass", bypass, nullptr);
    MemoryOutputStream out;
    state.writeToStream(out);
    return {out.getData(), out.getDataSize()};
}

bool validNumber(const String &value)
{
    if (value.isEmpty() || value.length() > 80)
        return false;
    const auto *p = value.toRawUTF8();
    if (*p == '+' || *p == '-')
        ++p;
    auto digits = [&]
    {
        int count = 0;
        while (*p >= '0' && *p <= '9')
        {
            ++p;
            ++count;
        }
        return count;
    };
    int count = digits();
    if (*p == '.')
    {
        ++p;
        count += digits();
    }
    if (count == 0)
        return false;
    if (*p == 'e' || *p == 'E')
    {
        ++p;
        if (*p == '+' || *p == '-')
            ++p;
        if (digits() == 0)
            return false;
    }
    return *p == 0 && std::isfinite(static_cast<float>(value.getDoubleValue()));
}

Result processorPortion(const PresetView &view, size_t &size)
{
    size = view.componentBytes;
    constexpr auto magic = sizeof(wrapperMarker) - 1;
    if (size < magic || std::memcmp(view.component + size - magic, wrapperMarker, magic) != 0)
        return Result::ok();
    if (size < magic + 16)
        return invalid("truncated JUCE wrapper state.");
    const auto privateBytes = read64(view.component + size - magic - 8);
    if (privateBytes > size - magic - 16)
        return invalid("invalid JUCE wrapper length.");
    size -= magic + 16 + (size_t)privateBytes;
    if (read64(view.component + size) != 0)
        return invalid("invalid JUCE wrapper separator.");
    if (privateBytes != 0 && classDevice(view.cid))
    {
        static const auto bypassOff = wrapperProperties(false), bypassOn = wrapperProperties(true);
        const auto *content = view.component + size + 8;
        auto matches = [&](const MemoryBlock &expected)
        {
            return privateBytes == expected.getSize() &&
                   std::memcmp(content, expected.getData(), expected.getSize()) == 0;
        };
        if (!matches(bypassOff) && !matches(bypassOn))
            return invalid("invalid Undercut wrapper state.");
    }
    return Result::ok();
}

Result validateNative(const Device &device, const unsigned char *data, size_t size)
{
    if(String(device.id)=="meridian") return meridian::validateState(data,size);
    if (size < 9 || size > maxNativeStateBytes || read32(data) != 0x21324356u)
        return invalid("unsupported Undercut state payload.");
    const auto textSize = read32(data + 4);
    if (textSize == 0 || textSize > size - 8 || size - 8 - textSize > 8)
        return invalid("invalid native XML state length.");
    if (std::memchr(data + 8, 0, textSize) != nullptr)
        return invalid("embedded null in native state.");
    for (size_t i = 8 + textSize; i < size; ++i)
        if (data[i] != 0)
            return invalid("unexpected trailing native state data.");
    const auto *xmlData = reinterpret_cast<const char *>(data + 8);
    if (!CharPointer_UTF8::isValidString(xmlData, (int)textSize))
        return invalid("invalid UTF-8 in native state.");
    const auto xml = String::fromUTF8(xmlData, (int)textSize);
    if (xml.contains("<!"))
        return invalid("unsupported native XML declaration.");
    // APVTS state is flat. Bound nesting before the XML parser visits the document.
    int depth = 0, roots = 0;
    char quoted = 0;
    bool inTag = false;
    char tag = 0;
    for (size_t i = 0; i < textSize; ++i)
    {
        const char c = xmlData[i];
        if (quoted)
        {
            if (c == quoted)
                quoted = 0;
            continue;
        }
        if (inTag && (c == '\'' || c == '\"'))
        {
            quoted = c;
            continue;
        }
        if (c == '<' && i + 1 < textSize)
        {
            tag = xmlData[i + 1];
            inTag = true;
            if (tag != '/' && tag != '?')
            {
                if (depth == 0 && ++roots > 1)
                    return invalid("multiple native state roots.");
                if (++depth > 8)
                    return invalid("native XML nesting exceeds its schema.");
            }
        }
        if (c == '>' && inTag)
        {
            if (tag == '/' || (tag != '?' && i > 0 && xmlData[i - 1] == '/'))
                --depth;
            if (depth < 0)
                return invalid("unmatched native XML element.");
            inTag = false;
        }
    }
    if (inTag || quoted || depth != 0 || roots != 1)
        return invalid("incomplete native XML state.");
    auto root = parseXML(xml);
    if (!root || !root->hasTagName(device.root))
        return invalid("component state does not match " + String(device.name) + ".");
    if (root->hasTagName("VECTORPOLY"))
    {
        vectorMorph::Bank bank;
        if (!vectorMorph::load(ValueTree::fromXml(*root), bank))
            return invalid("invalid Vector Poly morph corner data.");
    }
    std::set<String> ids;
    for (const auto *child : root->getChildIterator())
    {
        if (!child->hasTagName("PARAM") || child->getNumChildElements() != 0)
            return invalid("unexpected native parameter node.");
        const auto id = child->getStringAttribute("id"), value = child->getStringAttribute("value");
        if (id.isEmpty() || id.length() > 256 || !ids.insert(id).second || ids.size() > 8192)
            return invalid("missing or duplicate native parameter.");
        if (!validNumber(value))
            return invalid("non-finite or invalid native parameter value.");
    }
    return ids.empty() ? invalid("empty native parameter state.") : Result::ok();
}

Result validateComponent(const PresetView &view, size_t &nativeBytes)
{
    if (auto result = processorPortion(view, nativeBytes); result.failed())
        return result;
    if (auto *d = classDevice(view.cid))
        return validateNative(*d, view.component, nativeBytes);
    return Result::ok();
}

struct HostedCapture final : ExtensionsVisitor
{
    MemoryBlock file;
    bool available = false;
    void visitVST3Client(const VST3Client &client) override
    {
        available = true;
        file = client.getPreset();
    }
};
struct HostedApply final : ExtensionsVisitor
{
    explicit HostedApply(const MemoryBlock &source) : file(source) {}
    const MemoryBlock &file;
    bool applied = false;
    void visitVST3Client(const VST3Client &client) override { applied = client.setPreset(file); }
};
} // namespace

juce::Result capture(juce::AudioProcessor &processor, const juce::String &builtinId,
                     juce::MemoryBlock &destination)
{
    using namespace juce;
    if (auto *hosted = dynamic_cast<AudioPluginInstance *>(&processor))
    {
        MemoryBlock session;
        hosted->getStateInformation(session); // flush pending controller edits before VST3's snapshot
        HostedCapture snapshot;
        hosted->getExtensions(snapshot);
        if (!snapshot.available)
            return Result::fail("This hosted plug-in does not expose a VST3 preset interface.");
        PresetView parsed;
        if (auto result = parse(snapshot.file, parsed); result.failed())
            return result;
        size_t stateBytes;
        if (auto result = validateComponent(parsed, stateBytes); result.failed())
            return result;
        destination = std::move(snapshot.file);
        return Result::ok();
    }
    const auto *d = nativeDevice(builtinId, processor);
    if (!d)
        return Result::fail("Unknown built-in VST3 device.");
    MemoryBlock state;
    processor.getStateInformation(state);
    if (auto result = validateNative(*d, static_cast<const unsigned char *>(state.getData()), state.getSize());
        result.failed())
        return result;
    const auto properties = wrapperProperties(false);
    MemoryOutputStream wrapper;
    wrapper.writeInt64(0);
    wrapper.write(properties.getData(), properties.getSize());
    wrapper.writeInt64((int64)properties.getSize());
    wrapper.write(wrapperMarker, sizeof(wrapperMarker) - 1);
    const auto componentBytes = state.getSize() + wrapper.getDataSize();
    MemoryOutputStream out;
    out.write("VST3", 4);
    out.writeInt(1);
    out.write(d->cid, 32);
    out.writeInt64((int64)(headerBytes + componentBytes));
    out.write(state.getData(), state.getSize());
    out.write(wrapper.getData(), wrapper.getDataSize());
    out.write("List", 4);
    out.writeInt(1);
    out.write("Comp", 4);
    out.writeInt64((int64)headerBytes);
    out.writeInt64((int64)componentBytes);
    MemoryBlock complete(out.getData(), out.getDataSize());
    destination = std::move(complete);
    return Result::ok();
}

juce::Result apply(juce::AudioProcessor &processor, const juce::String &builtinId, const juce::MemoryBlock &file)
{
    using namespace juce;
    PresetView incoming;
    if (auto result = parse(file, incoming); result.failed())
        return result;
    size_t stateBytes;
    if (auto result = validateComponent(incoming, stateBytes); result.failed())
        return result;
    if (auto *hosted = dynamic_cast<AudioPluginInstance *>(&processor))
    {
        MemoryBlock before;
        hosted->getStateInformation(before);
        if (before.isEmpty() || before.getSize() > 2 * maxPresetBytes)
            return Result::fail("Cannot snapshot the existing VST3 state safely.");
        HostedCapture snapshot;
        hosted->getExtensions(snapshot);
        if (!snapshot.available)
            return Result::fail("This hosted plug-in is not VST3.");
        PresetView previous;
        if (auto result = parse(snapshot.file, previous); result.failed())
            return Result::fail("Cannot verify the target plug-in class.");
        if (previous.cid != incoming.cid)
            return Result::fail("This preset belongs to a different VST3 plug-in.");
        HostedApply restore(file);
        hosted->getExtensions(restore);
        if (!restore.applied)
        {
            hosted->setStateInformation(before.getData(), (int)before.getSize());
            return Result::fail("The VST3 plug-in rejected the preset.");
        }
        // PresetFile updates the component and controller. JUCE's hosted parameter cache is updated
        // by its session-state path; refresh that cache so automation and knob text reflect the new state.
        MemoryBlock synchronized;
        hosted->getStateInformation(synchronized);
        if (synchronized.isEmpty() || synchronized.getSize() > std::numeric_limits<int>::max())
        {
            hosted->setStateInformation(before.getData(), (int)before.getSize());
            return Result::fail("The VST3 plug-in could not synchronize the restored state.");
        }
        hosted->setStateInformation(synchronized.getData(), (int)synchronized.getSize());
        return Result::ok();
    }
    const auto *d = nativeDevice(builtinId, processor);
    if (!d || incoming.cid != d->cid)
        return Result::fail("This preset belongs to a different VST3 plug-in.");
    processor.setStateInformation(incoming.component, (int)stateBytes);
    return Result::ok();
}
} // namespace studio::presets
