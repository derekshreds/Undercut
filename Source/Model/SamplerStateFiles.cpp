#include "SamplerStateFiles.h"
#include "DeviceSlots.h"
#include "PublishFile.h"
#include "Meridian.h"
#include <juce_cryptography/juce_cryptography.h>
#include <map>
#include <filesystem>
#if JUCE_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace studio::samplerFiles
{
using namespace juce;
namespace
{
constexpr const char* directory="Sources/Instruments/Meridian";
bool hashValid(const String& hash){return hash.length()==64 && hash.containsOnly("0123456789abcdef");}
bool regularPath(const File& root, const String& path)
{
    if(root==File{} || !root.isDirectory() || root.isSymbolicLink())return false;
    auto f=root;
    for(auto element:StringArray::fromTokens(path,"/",""))
    {
        f=f.getChildFile(element);
        if(f.isSymbolicLink())return false;
       #if JUCE_WINDOWS
        const auto attr=GetFileAttributesW(f.getFullPathName().toWideCharPointer());
        if(attr!=INVALID_FILE_ATTRIBUTES && (attr&FILE_ATTRIBUTE_REPARSE_POINT)!=0)return false;
       #endif
    }
    return true;
}
Result install(const File& root,const String& hash,const uint8* bytes,int count)
{
    const auto relative=pathFor(hash);
    if(!regularPath(root,relative))return Result::fail("Choose a project-local sampler media folder.");
    const auto file=root.getChildFile(relative);
    auto valid=[&]{return file.existsAsFile() && file.getSize()==count && SHA256(file).toHexString()==hash;};
    if(file.exists())return valid()?Result::ok():Result::fail("Stored sampler data changed at "+relative);
    if(auto r=file.getParentDirectory().createDirectory();r.failed())return r;
    StagingFile temp(file);
    if(!temp.getFile().replaceWithData(bytes,size_t(count)))return Result::fail("Could not collect "+relative);
    if(!publishNewFile(temp.getFile(),file) && !valid())return Result::fail("Could not publish "+relative);
    return Result::ok();
}
}
String pathFor(const String& hash){return String(directory)+"/"+hash+".samplepart";}
var encodeRef(const SamplerStateRef& ref)
{
    DynamicObject::Ptr obj=new DynamicObject;
    obj->setProperty("version",1);obj->setProperty("bytes",ref.bytes);obj->setProperty("sha256",ref.sha256);
    Array<var> parts;for(const auto& part:ref.parts)parts.add(part);obj->setProperty("parts",parts);
    return var(obj.get());
}
Result decodeRef(const var& input,std::shared_ptr<const SamplerStateRef>& out)
{
    auto* parts=input["parts"].getArray();
    const auto length=input["bytes"];const int64 bytes=length;
    if(!input.isObject() || int(input["version"])!=1 || !(length.isInt()||length.isInt64()) ||
       bytes<1 || bytes>int64(meridian::maxStateBytes) || !hashValid(input["sha256"].toString()) ||
       !parts || parts->size()!=(bytes+blockBytes-1)/blockBytes)
        return Result::fail("Invalid Meridian media reference.");
    auto ref=std::make_shared<SamplerStateRef>();ref->bytes=int(bytes);ref->sha256=input["sha256"].toString();
    for(const auto& v:*parts){
        if(!v.isString() || !hashValid(v.toString()))return Result::fail("Invalid Meridian media checksum.");
        ref->parts.push_back(v.toString());
    }
    out=ref;return Result::ok();
}
Result read(const File& root,const SamplerStateRef& ref,MemoryBlock& result)
{
    if(ref.bytes<1 || size_t(ref.bytes)>meridian::maxStateBytes ||
       ref.parts.size()!=(size_t(ref.bytes)+blockBytes-1)/blockBytes)return Result::fail("Invalid Meridian state extent.");
    MemoryBlock bytes(size_t(ref.bytes),false);auto* to=static_cast<uint8*>(bytes.getData());int offset=0;
    for(const auto& part:ref.parts){
        if(!hashValid(part))return Result::fail("Invalid Meridian sample checksum.");
        const auto rel=pathFor(part);
        if(!regularPath(root,rel))return Result::fail("Unsafe sampler source "+rel);
        FileInputStream stream(root.getChildFile(rel));const int count=jmin(blockBytes,ref.bytes-offset);
        if(!stream.openedOk() || stream.getTotalLength()!=count || stream.read(to+offset,count)!=count ||
           SHA256(to+offset,size_t(count)).toHexString()!=part)
            return Result::fail("Missing or changed sampler source "+rel);
        offset+=count;
    }
    if(SHA256(bytes).toHexString()!=ref.sha256)return Result::fail("Meridian kit checksum mismatch.");
    if(auto r=meridian::validateState(bytes.getData(),bytes.getSize());r.failed())return r;
    result=std::move(bytes);return Result::ok();
}
Result collect(Session& s,const File& dest)
{
    struct Change {PluginSlot* slot;String id;std::shared_ptr<const SamplerStateRef> ref;};
    std::vector<Change> changes;Result status=Result::ok();
    visitDeviceSlots(s,[&](int,int,PluginSlot& slot,const String& id){
        if(status.failed() || (id!="meridian" && id!="builtin:meridian") || slot.state.isEmpty())return;
        const auto dot=slot.state.indexOfChar('.');
        const auto size=dot>0 && dot<=10?slot.state.substring(0,dot):String{};
        const auto bytes=size.getLargeIntValue();
        if(size.isEmpty() || !size.containsOnly("0123456789") || bytes<1 || bytes>int64(meridian::maxStateBytes) ||
           slot.state.getNumBytesAsUTF8()!=size_t(dot+1+(bytes*8+5)/6)){
            status=Result::fail("Invalid saved Meridian state size.");return;
        }
        MemoryBlock raw;
        if(!raw.fromBase64Encoding(slot.state) || raw.getSize()!=size_t(bytes)){
            status=Result::fail("Invalid saved Meridian state.");return;
        }
        if(auto r=meridian::validateState(raw.getData(),raw.getSize());r.failed()){status=r;return;}
        if(bytes<64*1024){changes.push_back({&slot,id,{}});return;}
        auto ref=std::make_shared<SamplerStateRef>();ref->bytes=int(bytes);ref->sha256=SHA256(raw).toHexString();
        const auto* data=static_cast<const uint8*>(raw.getData());
        for(int at=0;at<bytes;at+=blockBytes){
            int count=jmin(blockBytes,int(bytes)-at);const auto hash=SHA256(data+at,size_t(count)).toHexString();
            if(auto r=install(dest,hash,data+at,count);r.failed()){status=r;return;}
            ref->parts.push_back(hash);
        }
        changes.push_back({&slot,id,std::move(ref)});
    });
    if(status.wasOk())for(auto& edit:changes){
        auto& slot=*edit.slot;if(slot.identifier.isEmpty())slot.identifier=edit.id;
        slot.samplerState=std::move(edit.ref);if(slot.samplerState)slot.state.clear();
    }
    return status;
}
void hydrate(Session& s,const File& root)
{
    struct Cached {SamplerStateRef ref;String state;};std::map<String,Cached> loaded;
    visitDeviceSlots(s,[&](int,int,PluginSlot& slot,const String&){
        if(!slot.samplerState || slot.state.isNotEmpty())return;
        const auto& ref=*slot.samplerState;auto it=loaded.find(ref.sha256);
        if(it!=loaded.end() && it->second.ref.bytes==ref.bytes && it->second.ref.parts==ref.parts){slot.state=it->second.state;return;}
        MemoryBlock bytes;if(read(root,ref,bytes).wasOk()){
            slot.state=bytes.toBase64Encoding();loaded.emplace(ref.sha256,Cached{ref,slot.state});
        }
    });
}
void inlineAvailable(Session& s)
{
    visitDeviceSlots(s,[](int,int,PluginSlot& slot,const String&){if(slot.state.isNotEmpty())slot.samplerState.reset();});
}
}
