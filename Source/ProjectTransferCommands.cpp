#include "ProjectTransferCommands.h"
#include "Model/ProjectTransfer.h"
#include <iostream>

namespace studio
{
using namespace juce;
namespace
{
constexpr const char* modes[]{"--pack-project","--unpack-project","--verify-package","--audit-project","--index-project","--restore-project-media"};
}
bool isProjectTransferCommand(const StringArray& args)
{
    return std::any_of(std::begin(modes),std::end(modes),[&](auto flag){return args.contains(flag);});
}
int runProjectTransferCommand(const StringArray& args)
{
    auto file = [&](const String& key){
        const auto pos = args.indexOf(key);
        if (pos < 0 || pos+1 >= args.size() || args[pos+1].startsWith("--")) return File{};
        return File::getCurrentWorkingDirectory().getChildFile(args[pos+1]);
    };
    auto fail = [](const String& message){std::cerr<<message<<'\n';return 1;};
    const char* mode=nullptr;
    for (auto flag:modes) if (args.contains(flag)) {if(mode)return fail("Choose one project transfer command.");mode=flag;}
    if (!mode) return fail("Choose a project transfer command.");
    const File in=file(mode), out=file("--output");
    if(!in.existsAsFile())return fail("Choose an existing project file or archive.");
    Result result=Result::ok();
    if (args.contains("--verify-package")) result=projectTransfer::verify(in);
    else if (args.contains("--unpack-project"))
    {
        if(out==File{})return fail("Choose a new destination folder with --output.");
        File manifest;
        result=projectTransfer::unpack(in,out,manifest);
        if(result.wasOk())std::cout<<manifest.getFullPathName()<<'\n';
    }
    else
    {
        Session s;
        if (auto r=loadSession(in,s); r.failed()) return fail(r.getErrorMessage());
        if (args.contains("--pack-project"))
        {
            if(out==File{})return fail("Choose a new .undercutpack file with --output.");
            Engine engine;
            result=projectTransfer::pack(s,engine.projectDevices(s),out,!args.contains("--working"),args.contains("--allow-missing"));
        }
        else
        {
            projectMedia::Audit audit;
            if(auto r=projectMedia::scan(s,audit);r.failed())return fail(r.getErrorMessage());
            if(args.contains("--index-project"))result=projectMedia::writeIndex(s,audit);
            else if(args.contains("--restore-project-media"))
            {
                auto search=file("--search");
                if(!search.isDirectory())return fail("Choose a search directory with --search.");
                std::vector<projectMedia::Match> all,exact;
                if(auto r=projectMedia::search(audit,{search},all);r.failed())return fail(r.getErrorMessage());
                StringArray seen;
                for(const auto& match:all)if(match.exact&&!seen.contains(match.path)){seen.add(match.path);exact.push_back(match);}
                const auto missing=std::count_if(audit.entries.begin(),audit.entries.end(),[](const auto& entry){
                    return entry.status==projectMedia::Status::missing;
                });
                if(missing>0 && exact.empty())return fail("No missing source matched a recorded original in that directory.");
                StringArray restored;
                result=projectMedia::restoreExact(audit,exact,restored);
                if(result.wasOk())
                {
                    std::cout<<restored.joinIntoString("\n")<<'\n';
                    if(restored.size()<missing)
                        return fail(String(int(missing)-restored.size())+" missing sources still need an original.");
                }
            }
            else
            {
                Array<var> rows;
                for(const auto& e:audit.entries)
                {
                    DynamicObject::Ptr row=new DynamicObject;
                    row->setProperty("path",e.path);row->setProperty("status",projectMedia::statusName(e.status));
                    row->setProperty("role",e.role);row->setProperty("expectedSHA256",e.expectedSha256);
                    row->setProperty("actualSHA256",e.actualSha256);row->setProperty("detail",e.detail);
                    rows.add(var(row.get()));
                }
                DynamicObject::Ptr report=new DynamicObject;
                report->setProperty("indexed",audit.indexed);report->setProperty("entries",rows);report->setProperty("warnings",audit.warnings);
                std::cout<<JSON::toString(var(report.get()))<<'\n';
            }
        }
    }
    return result.wasOk()?0:fail(result.getErrorMessage());
}
}
