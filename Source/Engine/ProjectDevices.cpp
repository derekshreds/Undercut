#include "ProjectDevices.h"
#include "../Model/DeviceSlots.h"
#include "Builtins.h"
#include <pluginterfaces/base/ipluginbase.h>
#if JUCE_MAC
#include <CoreFoundation/CoreFoundation.h>
#elif JUCE_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif JUCE_LINUX || JUCE_BSD
#include <dlfcn.h>
#endif

namespace studio::projectDevices
{
using namespace juce;
namespace
{
String nameInIdentifier(const String& id)
{
    if(!id.startsWith("VST3-"))return id;
    return id.substring(5).upToLastOccurrenceOf("-",false,false).upToLastOccurrenceOf("-",false,false);
}
uint32_t juceClassHash(const String& cid)
{
    // JUCE's normalised VST3 uniqueId folds the four big-endian FUID words on every platform.
    uint32_t result=0;
    for(int i=0;i<32;i+=8)result=result*31u+uint32_t(cid.substring(i,i+8).getHexValue32());
    return result;
}
bool legacyMatch(const String& id,const PluginDescription& desc,bool sameFile)
{
    if(!id.startsWith("VST3-") || nameInIdentifier(id)!=desc.name)return false;
    const auto last=id.fromLastOccurrenceOf("-",false,false);
    if(last.isEmpty() || last.length()>8 || !last.containsOnly("abcdefABCDEF0123456789"))return false;
    const auto hex=uint32_t(last.getHexValue32());
    if(hex!=uint32_t(desc.uniqueId) && (desc.deprecatedUid==0 || hex!=uint32_t(desc.deprecatedUid)))return false;
    return !sameFile || desc.matchesIdentifierString(id);
}
String metadataClass(const PluginDescription& desc)
{
    const File bundle(desc.fileOrIdentifier);
    if(!bundle.isDirectory())return {};
    for(const auto* relative:{"Contents/Resources/moduleinfo.json","Contents/moduleinfo.json"})
    {
        auto f=bundle.getChildFile(relative);
        if(!f.existsAsFile() || f.getSize()>4*1024*1024)continue;
        const auto metadata=JSON::parse(f);
        if(const auto* classes=metadata["Classes"].getArray())
        {
            String found;
            for(const auto& item:*classes)
            {
                const auto cid=item["CID"].toString().toUpperCase();
                if(item["Category"].toString()!="Audio Module Class" || item["Name"].toString()!=desc.name ||
                    !validVstClassId(cid) || juceClassHash(cid)!=uint32_t(desc.uniqueId))continue;
                if(found.isNotEmpty() && found!=cid)return {}; // A colliding shell requires the actual instance.
                found=cid;
            }
            return found;
        }
    }
    return {};
}
String factoryClass(void* symbol,const PluginDescription& desc)
{
    if(!symbol)return {};
    auto getFactory=reinterpret_cast<GetFactoryProc>(symbol);
    auto* factory=getFactory();
    if(!factory)return {};
    const ScopeGuard release{[&]{factory->release();}};
    const auto count=factory->countClasses();
    String match;
    for(int i=0;i<count;++i)
    {
        Steinberg::PClassInfo c{};
        if(factory->getClassInfo(i,&c)!=Steinberg::kResultOk || std::strncmp(c.category,"Audio Module Class",sizeof(c.category))!=0)continue;
        const auto end=std::find(std::begin(c.name),std::end(c.name),'\0');
        if(String::fromUTF8(c.name,int(end-c.name)).trim()!=desc.name)continue;
        char id[33]{};
        Steinberg::FUID(c.cid).toString(id);
        const auto cid=String::fromUTF8(id,32).toUpperCase();
        if(!validVstClassId(cid) || juceClassHash(cid)!=uint32_t(desc.uniqueId))continue;
        if(match.isNotEmpty() && match!=cid)return {}; // Ask the actual instance if a shell has a hash collision.
        match=cid;
    }
    return match;
}
String loadedFactoryClass(const PluginDescription& desc)
{
    // JUCE owns the module lifecycle. Query only an already-loaded binary, without running an extra
    // bundle entry/exit or instantiating a second processor. Factory discovery works for effects
    // that have no serializable preset and avoids copying large sampler states just to read a UID.
    const File module(desc.fileOrIdentifier);
#if JUCE_MAC
    const auto path=module.getFullPathName();const auto* utf=path.toRawUTF8();
    auto url=CFURLCreateFromFileSystemRepresentation(nullptr,reinterpret_cast<const UInt8*>(utf),CFIndex(path.getNumBytesAsUTF8()),true);
    if(!url)return {};
    const ScopeGuard dropUrl{[&]{CFRelease(url);}};
    auto bundle=CFBundleCreate(nullptr,url);
    if(!bundle)return {};
    const ScopeGuard dropBundle{[&]{CFRelease(bundle);}};
    return CFBundleIsExecutableLoaded(bundle)?factoryClass(CFBundleGetFunctionPointerForName(bundle,CFSTR("GetPluginFactory")),desc):String{};
#elif JUCE_WINDOWS || JUCE_LINUX || JUCE_BSD
    Array<File> binaries;
    if(module.isDirectory())
    {
        for(const auto& arch:module.getChildFile("Contents").findChildFiles(File::findDirectories,false))
#if JUCE_WINDOWS
            binaries.add(arch.getChildFile(module.getFileName()));
#else
            binaries.add(arch.getChildFile(module.getFileNameWithoutExtension()+".so"));
#endif
    }
    else binaries.add(module);
    for(const auto& executable:binaries)
    {
#if JUCE_WINDOWS
        if(auto handle=GetModuleHandleW(executable.getFullPathName().toWideCharPointer()))
        {
            auto cid=factoryClass(reinterpret_cast<void*>(GetProcAddress(handle,"GetPluginFactory")),desc);
            if(cid.isNotEmpty())return cid;
        }
#else
        if(auto* handle=dlopen(executable.getFullPathName().toRawUTF8(),RTLD_NOLOAD|RTLD_LAZY))
        {
            const ScopeGuard close{[&]{dlclose(handle);}};
            auto cid=factoryClass(dlsym(handle,"GetPluginFactory"),desc);
            if(cid.isNotEmpty())return cid;
        }
#endif
    }
    return {};
#else
    return {};
#endif
}
struct ClassReader final:ExtensionsVisitor
{
    String cid;
    void visitVST3Client(const VST3Client& client) override
    {
        // JUCE obtains this preset header from the factory's actual component class. Its controller can
        // have a different CID. Only the fixed-width class ID is retained; the snapshot stays transient.
        const auto preset=client.getPreset();
        if(preset.getSize()<48)return;
        const auto* p=static_cast<const char*>(preset.getData());
        if(std::memcmp(p,"VST3",4)!=0 || ByteOrder::littleEndianInt(p+4)!=1)return;
        for(int i=8;i<40;++i)if(CharacterFunctions::getHexDigitValue(static_cast<juce_wchar>(static_cast<unsigned char>(p[i])))<0)return;
        cid=String::fromUTF8(p+8,32).toUpperCase();
    }
};
}
Match resolve(const PluginSlot& slot,const String& id,const Array<PluginDescription>& catalog)
{
    Match result;
    auto& row=result.device;
    row.instanceId=slot.instanceId;row.identifier=id;row.bypassed=slot.bypass;row.classId=slot.classId.toUpperCase();
    row.name=slot.deviceName.isNotEmpty()?slot.deviceName:nameInIdentifier(id);
    row.manufacturer=slot.manufacturer;
    if(const auto native=builtinName(id);native.isNotEmpty() && row.classId.isEmpty())
    {row.name=native;row.availability=DeviceAvailability::native;return result;}
    if(row.classId.isNotEmpty() && !validVstClassId(row.classId))
    {row.availability=DeviceAvailability::mismatch;row.detail="The saved VST3 component class ID is invalid.";return result;}
    struct Candidate {PluginDescription desc;String cid;bool preferred=false,original=false;};
    std::vector<Candidate> possible;
    bool sameName=false;
    const auto expected=juceClassHash(row.classId);
    for(const auto& d:catalog)
    {
        if(d.pluginFormatName!="VST3")continue;
        const bool original=legacyMatch(id,d,true);
        const bool legacy=legacyMatch(id,d,false) && (slot.manufacturer.isEmpty() || slot.manufacturer==d.manufacturerName);
        const bool hinted=slot.preferredIdentifier.isNotEmpty() && legacyMatch(slot.preferredIdentifier,d,true);
        const bool compatible=row.classId.isEmpty()?legacy:(expected==uint32_t(d.uniqueId));
        if(!compatible && d.name!=row.name && !original && !hinted)continue;
        if(!File::isAbsolutePath(d.fileOrIdentifier) || !File(d.fileOrIdentifier).exists())continue;
        if(!compatible){sameName=true;continue;}
        const auto cid=metadataClass(d);
        if(cid.isNotEmpty() && row.classId.isNotEmpty() && row.classId!=cid){sameName=true;continue;}
        possible.push_back({d,cid,hinted,original});
    }
    auto choice=possible.end();
    auto pick=[&](auto predicate)
    {
        if(choice!=possible.end())return;
        if(std::count_if(possible.begin(),possible.end(),predicate)==1)
            choice=std::find_if(possible.begin(),possible.end(),predicate);
    };
    pick([](const auto& x){return x.preferred;});
    pick([](const auto& x){return x.original;});
    if(choice==possible.end() && possible.size()==1)choice=possible.begin();
    if(choice!=possible.end())
    {
        result.candidate=choice->desc;result.advertisedClass=choice->cid;
        row.name=choice->desc.name;row.manufacturer=choice->desc.manufacturerName;row.location=choice->desc.fileOrIdentifier;
        if(row.classId.isEmpty())row.classId=choice->cid;
        row.availability=DeviceAvailability::available;
    }
    else if(possible.size()>1)
    {row.availability=DeviceAvailability::ambiguous;row.detail="Multiple matching installations. Choose the intended VST3.";}
    else if(sameName)
    {row.availability=DeviceAvailability::mismatch;row.detail="The installed VST3 has a different component identity.";}
    else
    {row.availability=DeviceAvailability::missing;row.detail="The saved VST3 is absent from the scanned installations.";}
    return result;
}
Result verifyInstance(AudioPluginInstance& instance,const PluginSlot& saved,Match& match)
{
    ClassReader actual;
    if(match.candidate)actual.cid=loadedFactoryClass(*match.candidate);
    if(actual.cid.isEmpty())instance.getExtensions(actual);
    const auto expected=saved.classId.isNotEmpty()?saved.classId.toUpperCase():match.advertisedClass;
    if((actual.cid.isEmpty() && saved.classId.isNotEmpty()) ||
       (actual.cid.isNotEmpty() && expected.isNotEmpty() && actual.cid!=expected))
    {
        match.device.availability=DeviceAvailability::mismatch;
        match.device.detail=actual.cid.isEmpty()?"The instantiated VST3 could not confirm its component class.":
            "The instantiated VST3 component class differs from the saved or advertised class.";
        return Result::fail(match.device.detail);
    }
    if(actual.cid.isNotEmpty() && match.candidate && juceClassHash(actual.cid)!=uint32_t(match.candidate->uniqueId))
    {
        match.device.availability=DeviceAvailability::mismatch;
        match.device.detail="The loaded component differs from its scanned identity.";
        return Result::fail(match.device.detail);
    }
    if(actual.cid.isEmpty())match.device.detail="Using the legacy registered name and code. This device did not expose a full class ID.";
    match.device.classId=actual.cid;
    return Result::ok();
}
String diagnostic(const ProjectDevice& d)
{
    return "Plug-in unavailable: "+d.name+(d.detail.isNotEmpty()?" ("+d.detail+")":"");
}
}
