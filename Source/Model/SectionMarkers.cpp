#include "SectionMarkers.h"
#include "SectionEdit.h"
#include "ProjectMedia.h"
#include <set>
#include <map>

namespace studio::sectionMarkers
{
using namespace juce;
namespace
{
bool label(const String& value, int length)
{
    for (auto c:value) if(c<32 || (c>=127 && c<=159))return false;
    return value.isNotEmpty() && value == value.trim() && value.length() <= length &&
           !value.containsAnyOf("\r\n\t");
}
Result validateMarkers(const std::vector<SongSection>& markers, double end, std::set<String>& ids)
{
    if (markers.size() > maxSections) return Result::fail("The project contains too many sections.");
    if (!markers.empty() && markers.front().beat != 0.) return Result::fail("The first section starts at beat zero.");
    double previous = -1.;
    for (const auto& mark : markers)
    {
        if (!label(mark.id,128) || !ids.insert(mark.id).second) return Result::fail("Section IDs must be unique.");
        if (!label(mark.name,160)) return Result::fail("Give each section a name of 1 to 160 characters.");
        if (!std::isfinite(mark.beat) || mark.beat <= previous || mark.beat >= end)
            return Result::fail("Place each section at a distinct beat inside the arrangement.");
        if (!mark.colour.isOpaque()) return Result::fail("Choose an opaque section color.");
        previous = mark.beat;
    }
    return Result::ok();
}
Result validateOrders(const std::vector<SectionOrder>& orders, const std::set<String>& markers)
{
    if (orders.size() > maxOrders) return Result::fail("The project contains too many running orders.");
    std::set<String> ids;
    for (const auto& order : orders)
    {
        if (!label(order.id,128) || !ids.insert(order.id).second || !label(order.name,160))
            return Result::fail("Each running order needs its own ID and name.");
        if (order.sections.empty() || order.sections.size() > maxSteps)
            return Result::fail("Choose between one and 4,096 section entries.");
        for (const auto& id : order.sections)
            if (!markers.count(id)) return Result::fail("A running order refers to a section outside the arrangement.");
    }
    return Result::ok();
}
}
String fileStem(const String& title)
{
    String visible;
    for(auto c:title)if(c>=32 && !(c>=127 && c<=159))visible+=String::charToString(c);
    auto stem=File::createLegalFileName(visible).trim().trimCharactersAtStart(".").trimEnd();
    while(stem.getNumBytesAsUTF8()>200) stem=stem.dropLastCharacters(1);
    if(stem.isEmpty())return "Section";
    if(!projectMedia::portablePath(stem+".wav"))stem="Section "+stem;
    return stem;
}
Result validate(const Session& s)
{
    if (s.sections.empty() && s.sectionOrders.empty()) return Result::ok();
    std::set<String> ids;
    if (auto r = validateMarkers(s.sections, ConductorMap(s).barStart(s.bars), ids); r.failed()) return r;
    return validateOrders(s.sectionOrders,ids);
}
Range<double> range(const Session& s,const String& id)
{
    for (size_t i=0; i<s.sections.size(); ++i)
        if (s.sections[i].id == id)
            return {s.sections[i].beat,i+1<s.sections.size() ? s.sections[i+1].beat : ConductorMap(s).barStart(s.bars)};
    return {};
}
Result put(Session& s, SongSection section)
{
    if (!std::isfinite(section.beat)) return Result::fail("Choose a finite section position.");
    auto next = s.sections;
    section.name = section.name.trim();
    auto it = std::find_if(next.begin(),next.end(),[&](const auto& mark){return mark.id==section.id;});
    if (it == next.end()) next.push_back(std::move(section));
    else *it = std::move(section);
    std::sort(next.begin(),next.end(),[](const auto& a,const auto& b){return a.beat < b.beat;});
    std::set<String> ids;
    if (auto r = validateMarkers(next,ConductorMap(s).barStart(s.bars),ids); r.failed()) return r;
    s.sections = std::move(next);
    return Result::ok();
}
Result remove(Session& s,const String& id)
{
    auto it = std::find_if(s.sections.begin(),s.sections.end(),[&](const auto& mark){return mark.id==id;});
    if (it == s.sections.end()) return Result::fail("Select a section to remove.");
    if (it == s.sections.begin() && s.sections.size() > 1) return Result::fail("Keep a section at beat zero.");
    const String removedId=id;
    s.sections.erase(it);
    for (auto& order : s.sectionOrders)
        order.sections.erase(std::remove(order.sections.begin(),order.sections.end(),removedId),order.sections.end());
    s.sectionOrders.erase(std::remove_if(s.sectionOrders.begin(),s.sectionOrders.end(),
                                        [](const auto& plan){return plan.sections.empty();}),s.sectionOrders.end());
    return Result::ok();
}
Result fromClips(Session& s,int index)
{
    if (!s.sections.empty()) return Result::fail("The project already has named sections.");
    if (!isPositiveAndBelow(index,int(s.tracks.size()))) return Result::fail("Select a track with named clips.");
    const auto& t=s.tracks[size_t(index)];
    std::map<double,String> names;
    for (const auto& c:t.clips)
    {
        auto name=c.name.trim();
        if (name.isNotEmpty()) names.emplace(c.beat,name.substring(0,160));
    }
    if (names.empty()) return Result::fail("The selected track has no named clips.");
    names.emplace(0.,"Intro");
    std::vector<SongSection> next;
    const Colour palette[]{t.colour.withAlpha(1.f),Colour(0xffa7b4f6),Colour(0xffe99aab),
                           Colour(0xff69cfc3),Colour(0xffdfaa79),Colour(0xffc798e8)};
    for (const auto& [beat,name]:names)
    {
        SongSection mark; mark.name=name; mark.beat=beat; mark.colour=palette[next.size()%std::size(palette)];
        next.push_back(std::move(mark));
    }
    std::set<String> ids;
    if (auto r=validateMarkers(next,ConductorMap(s).barStart(s.bars),ids); r.failed()) return r;
    s.sections=std::move(next);
    return Result::ok();
}
Result saveOrder(Session& s,SectionOrder order)
{
    auto plans=s.sectionOrders;
    order.name=order.name.trim();
    auto it=std::find_if(plans.begin(),plans.end(),[&](const auto& p){return p.id==order.id;});
    if (it==plans.end()) plans.push_back(std::move(order)); else *it=std::move(order);
    std::set<String> ids;
    for (auto& m:s.sections) ids.insert(m.id);
    if(auto r=validateOrders(plans,ids);r.failed())return r;
    s.sectionOrders=std::move(plans);
    return Result::ok();
}
namespace
{
Result publishArrangement(const Session &source, const String &name, Session &published, const File &destination,
                          const std::function<Result(Session &)> &build)
{
    if (!label(name.trim(),160) || source.folder==File{} || !source.folder.isDirectory())
        return Result::fail("Choose a name and an existing project folder for the arrangement version.");
    const auto title=fileStem(name);
    if (title.isEmpty()) return Result::fail("Give this version a valid filename.");
    const auto file=destination==File{} ? source.folder.getNonexistentChildFile(title,".undercut") : destination;
    if (!file.hasFileExtension("undercut") || file.getParentDirectory()!=source.folder || file.exists() || file.isSymbolicLink() || !projectMedia::portablePath(file.getFileName()))
        return Result::fail("Choose a new .undercut filename beside the source arrangement.");
    Session next;
    if (auto r = build(next); r.failed()) return r;
    next.name=name.trim(); next.manifestName=file.getFileName();
    if (auto r=saveSessionSnapshot(next,file);r.failed())return r;
    published=std::move(next);
    return Result::ok();
}
}
Result publishVersion(const Session &source, const std::vector<String> &order, const String &name, Session &published,
                      const File &destination, FrozenSectionPolicy policy)
{
    return publishArrangement(source, name, published, destination,
                              [&](Session &next) { return arrangeSections(source, order, next, policy); });
}
Result publishLoopVersion(const Session &source, LoopTimeEdit mode, const String &name, Session &published,
                          const File &destination, FrozenSectionPolicy policy)
{
    return publishArrangement(source, name, published, destination,
                              [&](Session &next) { return arrangeLoopTime(source, mode, next, policy); });
}
void encode(var& document,const Session& s)
{
    if (s.sections.empty()) return;
    Array<var> markers;
    for (const auto& m:s.sections)
    {
        DynamicObject::Ptr item=new DynamicObject;
        item->setProperty("id",m.id);item->setProperty("name",m.name);
        item->setProperty("beat",m.beat);item->setProperty("colour",m.colour.toString());
        markers.add(var(item.get()));
    }
    document.getDynamicObject()->setProperty("sections",markers);
    if (s.sectionOrders.empty())return;
    Array<var> orders;
    for (const auto& p:s.sectionOrders)
    {
        DynamicObject::Ptr item=new DynamicObject;
        item->setProperty("id",p.id);item->setProperty("name",p.name);
        Array<var> steps;for (const auto& id:p.sections)steps.add(id);
        item->setProperty("sections",steps);orders.add(var(item.get()));
    }
    document.getDynamicObject()->setProperty("sectionOrders",orders);
}
Result decode(const var& doc,Session& s)
{
    if (doc.hasProperty("sections"))
    {
        auto* rows=doc["sections"].getArray();
        if (!rows || size_t(rows->size())>maxSections)return Result::fail("Invalid song section list.");
        for (const auto& item:*rows)
        {
            auto pos=item["beat"];auto colour=item["colour"].toString();
            if (!item["id"].isString() || !item["name"].isString() || !(pos.isDouble()||pos.isInt()||pos.isInt64()) ||
                colour.length()!=8 || !colour.containsOnly("abcdefABCDEF0123456789"))
                return Result::fail("Invalid song section record.");
            s.sections.push_back({item["id"].toString(),item["name"].toString(),double(pos),Colour::fromString(colour)});
        }
    }
    if (doc.hasProperty("sectionOrders"))
    {
        auto* rows=doc["sectionOrders"].getArray();
        if (!rows || size_t(rows->size())>maxOrders)return Result::fail("Invalid running order list.");
        for(const auto& item:*rows)
        {
            auto* steps=item["sections"].getArray();
            if (!item["id"].isString() || !item["name"].isString() || !steps || size_t(steps->size())>maxSteps)
                return Result::fail("Invalid running order record.");
            SectionOrder order{item["id"].toString(),item["name"].toString(),{}};
            for(const auto& id:*steps)
            {
                if(!id.isString())return Result::fail("Invalid running order entry.");
                order.sections.push_back(id.toString());
            }
            s.sectionOrders.push_back(std::move(order));
        }
    }
    return validate(s);
}
}
