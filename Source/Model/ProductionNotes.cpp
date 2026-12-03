#include "ProductionNotes.h"
#include "DeviceSlots.h"
#include "PublishFile.h"
#include "Automation.h"
#include <algorithm>
#include <set>

namespace studio::productionNotes
{
using namespace juce;
File file(const Session& s)
{
    return s.folder.getChildFile("Guides").getChildFile(s.manifestName=="Session.undercut" ? String("Production.json") :
        File::createLegalFileName(s.manifestName.fromLastOccurrenceOf("/",false,false).upToLastOccurrenceOf(".",false,false))+" - Production.json");
}

bool isGuidePath(const String& path)
{
    if (!path.startsWithIgnoreCase("Guides/")) return false;
    const auto title = path.substring(7);
    const String suffix = " - Production.json";
    return !title.containsChar('/') &&
           (title.equalsIgnoreCase("Production.json") ||
            (title.length() > suffix.length() && title.endsWithIgnoreCase(suffix)));
}
namespace
{
constexpr int64 maxGuideBytes = 1024 * 1024;

Result valid(const Guide& guide)
{
    if(guide.name.trim().isEmpty() || guide.summary.length()>2000 || guide.chapters.size()>100 ||
        (guide.chapters.empty() && guide.summary.trim().isEmpty()))
        return Result::fail("Invalid production guide.");
    std::set<String> ids;
    for(const auto& c:guide.chapters)
        if(c.id.isEmpty() || !ids.insert(c.id).second || c.title.trim().isEmpty() || c.title.length()>160 || c.body.trim().isEmpty() ||
           c.body.length()>6000 || c.tracks.size()>128 || !std::isfinite(c.beats.getStart()) || !std::isfinite(c.beats.getEnd()) ||
           c.beats.getStart()<0 || c.beats.getEnd()>maxProjectQuarterNotes || c.beats.isEmpty())return Result::fail("Invalid chapter in production guide.");
    return Result::ok();
}

Result readStored(const Session& s, Draft& output)
{
    const auto path=file(s);
    MemoryBlock bytes;
    if(!path.existsAsFile() || path.isSymbolicLink() || path.getParentDirectory().isSymbolicLink() ||
        path.getSize()>maxGuideBytes || !path.loadFileAsData(bytes) || bytes.getSize()>size_t(maxGuideBytes))
        return Result::fail("This arrangement has no readable production guide.");
    const auto text = String::createStringFromData(bytes.getData(), int(bytes.getSize()));
    const auto v=JSON::parse(text);const auto* chapters=v["chapters"].getArray();
    if(v["format"].toString()!="Undercut production notes" || int(v["version"])!=1 || v["manifest"].toString()!=s.manifestName ||
        !chapters || chapters->size()>100)return Result::fail("This guide belongs to another arrangement.");
    Guide g;g.name=v["name"].toString();g.summary=v["summary"].toString();
    for(const auto& item:*chapters)
    {
        Chapter c;c.id=item["id"].toString();c.title=item["title"].toString();c.body=item["body"].toString();
        c.focusTrack=item["focusTrack"].toString();c.instance=item["instance"].toString();c.parameter=item["parameter"].toString();
        auto* ids=item["tracks"].getArray();
        if(!ids || ids->size()>128)return Result::fail("Invalid chapter track list.");
        for(auto& id:*ids)if(id.isString())c.tracks.addIfNotAlreadyThere(id.toString());else return Result::fail("Invalid chapter track.");
        auto start=item["startBeat"],end=item["endBeat"];
        if(!(start.isInt()||start.isDouble()||start.isInt64()) || !(end.isInt()||end.isDouble()||end.isInt64()))
            return Result::fail("Invalid chapter time.");
        c.beats={double(start),double(end)};g.chapters.push_back(std::move(c));
    }
    if(auto r=valid(g);r.failed())return r;
    output = {std::move(g), std::move(bytes)};
    return Result::ok();
}

String encodeGuide(const Session& s, const Guide& g)
{
    Array<var> rows;
    for(const auto& c:g.chapters){
        DynamicObject::Ptr a=new DynamicObject;a->setProperty("id",c.id);a->setProperty("title",c.title);a->setProperty("body",c.body);
        a->setProperty("startBeat",c.beats.getStart());a->setProperty("endBeat",c.beats.getEnd());a->setProperty("tracks",c.tracks);
        a->setProperty("focusTrack",c.focusTrack);a->setProperty("instance",c.instance);a->setProperty("parameter",c.parameter);rows.add(var(a.get()));
    }
    DynamicObject::Ptr o=new DynamicObject;o->setProperty("format","Undercut production notes");o->setProperty("version",1);
    o->setProperty("manifest",s.manifestName);o->setProperty("name",g.name);o->setProperty("summary",g.summary);o->setProperty("chapters",rows);
    return JSON::toString(var(o.get()), false, 17);
}

Result publishGuide(const Session& s, const Guide& guide, const MemoryBlock& expected, MemoryBlock& written)
{
    if (auto status = valid(guide); status.failed()) return status;
    const auto target = file(s);
    if (target.isSymbolicLink() || target.getParentDirectory().isSymbolicLink())
        return Result::fail("The production guide location is unavailable.");
    if (auto status = target.getParentDirectory().createDirectory(); status.failed()) return status;
    const auto text = encodeGuide(s, guide);
    if (text.getNumBytesAsUTF8() > size_t(maxGuideBytes))
        return Result::fail("The production guide is too large.");
    TemporaryFile staged(target);
    MemoryBlock replacement;
    if (!staged.getFile().replaceWithText(text, false, false, "\n") ||
        !staged.getFile().loadFileAsData(replacement))
        return Result::fail("Could not prepare the production guide.");
    if (expected.isEmpty())
    {
        if (!publishNewFile(staged.getFile(), target))
            return Result::fail("A production guide already occupies this location.");
    }
    else
    {
        MemoryBlock current;
        if (target.isSymbolicLink() || target.getParentDirectory().isSymbolicLink() ||
            !target.existsAsFile() || target.getSize() > maxGuideBytes ||
            !target.loadFileAsData(current) || current != expected)
            return Result::fail("The production guide changed. Cancel and reopen the editor to load the latest notes.");
        std::error_code error;
        std::filesystem::rename(std::filesystem::u8path(staged.getFile().getFullPathName().toRawUTF8()),
                                std::filesystem::u8path(target.getFullPathName().toRawUTF8()), error);
        if (error) return Result::fail("Could not replace the production guide.");
    }
    written = std::move(replacement);
    return Result::ok();
}

bool newChapterFits(const Session& session, const Chapter& chapter, double end)
{
    auto includes = [&](const String& id)
    {
        return std::any_of(session.tracks.begin(), session.tracks.end(),
                           [&](const auto& track) { return track.id == id; });
    };
    return chapter.beats.getStart() >= 0 && chapter.beats.getEnd() <= end &&
           std::all_of(chapter.tracks.begin(), chapter.tracks.end(), includes) &&
           (chapter.focusTrack.isEmpty() || includes(chapter.focusTrack)) &&
           (chapter.instance.isEmpty() || automation::locate(session, chapter.focusTrack, chapter.instance).has_value());
}
}

Result read(const Session& s, Guide& output)
{
    Draft draft;
    if (auto status = readStored(s, draft); status.failed()) return status;
    const auto end = ConductorMap(s).barStart(s.bars);
    for (auto& chapter : draft.guide.chapters)
        chapter.beats = chapter.beats.getIntersectionWith({0., end});
    output = std::move(draft.guide);
    return Result::ok();
}

Result write(const Session& s, const Guide& guide)
{
    MemoryBlock written;
    return publishGuide(s, guide, {}, written);
}

Result openDraft(const Session& s, Draft& output)
{
    const auto target = file(s);
    if (!target.exists() && !target.isSymbolicLink() && !target.getParentDirectory().isSymbolicLink())
    {
        output = {{s.name, {}, {}}, {}};
        return Result::ok();
    }
    return readStored(s, output);
}

Result saveDraft(const Session& s, Draft& draft)
{
    if (s.folder == File{} || !sessionFile(s).existsAsFile())
        return Result::fail("Save this project before writing production notes.");
    static CriticalSection inProcess;
    const ScopedLock hold(inProcess);
    InterProcessLock lock("Undercut-production-notes-" + String::toHexString(file(s).getFullPathName().hashCode64()));
    if (!lock.enter(300))
        return Result::fail("Another window is saving the production notes.");
    ScopeGuard unlock{[&] { lock.exit(); }};
    Draft current;
    if (auto status = openDraft(s, current); status.failed()) return status;
    if (draft.revision != current.revision)
        return Result::fail("The production guide changed. Cancel and reopen the editor to load the latest notes.");
    auto next = std::move(current.guide);
    next.name = draft.guide.name;
    next.summary = draft.guide.summary;
    const auto existing = next.chapters.size();
    if (draft.guide.chapters.size() < existing)
        return Result::fail("The draft is missing an existing chapter.");
    for (size_t i = 0; i < existing; ++i)
    {
        const auto& edit = draft.guide.chapters[i];
        if (edit.id != next.chapters[i].id)
            return Result::fail("The draft no longer matches its chapter order.");
        next.chapters[i].title = edit.title;
        next.chapters[i].body = edit.body;
    }
    const auto end = ConductorMap(s).barStart(s.bars);
    for (size_t i = existing; i < draft.guide.chapters.size(); ++i)
    {
        const auto& chapter = draft.guide.chapters[i];
        if (!newChapterFits(s, chapter, end))
            return Result::fail("The new chapter's listening range or featured control changed.");
        next.chapters.push_back(chapter);
    }
    MemoryBlock revision;
    if (auto status = publishGuide(s, next, draft.revision, revision); status.failed()) return status;
    draft = {std::move(next), std::move(revision)};
    return Result::ok();
}

Result publish(const Session& s,const String& summary,const std::vector<Lesson>& lessons)
{
    Guide guide;guide.name=s.name;guide.summary=summary;const ConductorMap clock(s);
    auto index=[&](const String& name){int got=-1;for(int i=0;i<int(s.tracks.size());++i)if(s.tracks[size_t(i)].name==name){if(got!=-1)return -1;got=i;}return got;};
    for(const auto& l:lessons){
        if(l.firstBar<1 || l.lastBar<l.firstBar || l.lastBar>s.bars)return Result::fail("Invalid listening range for "+l.title);
        Chapter c;c.id=Uuid().toString();c.title=l.title;c.body=l.body;c.beats={clock.barStart(l.firstBar-1),clock.barStart(l.lastBar)};
        for(auto& name:l.channels){int i=index(name);if(i<0)return Result::fail("Unknown guide channel "+name);c.tracks.addIfNotAlreadyThere(s.tracks[size_t(i)].id);}
        if(l.focusName.isNotEmpty()){
            const int i=index(l.focusName);if(i<0)return Result::fail("Unknown guided control channel "+l.focusName);
            c.focusTrack=s.tracks[size_t(i)].id;
            const bool trackView=l.parameter=="track:volume" || l.parameter=="track:pan" || l.parameter=="clip:notes";
            if(trackView)c.parameter=l.parameter;
            else if(auto* device=automation::device(s,{i,l.slot})){c.instance=device->instanceId;c.parameter=l.parameter;}
            if(!trackView && l.parameter.isNotEmpty() && c.instance.isEmpty())return Result::fail("Missing guided device for "+l.title);
        }
        guide.chapters.push_back(std::move(c));
    }
    return write(s,guide);
}
}
