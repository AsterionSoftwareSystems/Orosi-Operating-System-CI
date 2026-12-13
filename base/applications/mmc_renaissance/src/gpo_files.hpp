#pragma once
// Clean-room readers/writers of the local GPO side files the Group Policy Editor keeps next to
// Registry.pol: policy comments (comment.cmtx, [MS-GPREG] style XML) and the script lists
// (Scripts\scripts.ini and psscripts.ini, INI text). Paths come from IGroupPolicyObject::GetFileSysPath.
#include "console.hpp"
#include <map>
namespace orosi {
// comment.cmtx: policy identity ("namespace:name") -> comment text. A missing file is an empty map.
std::map<Text,Text> readPolicyComments(const Text& sectionDir);
// Rewrites the whole file (deleted when the map is empty).
void writePolicyComments(const Text& sectionDir,const std::map<Text,Text>& comments);
// One script entry of a scripts.ini section ([Startup], [Shutdown], [Logon], [Logoff]).
struct GpoScript { Text command,parameters; };
// Read a section of <sectionDir>\Scripts\<file> (scripts.ini or psscripts.ini); missing = empty.
std::vector<GpoScript> readScripts(const Text& sectionDir,const Text& file,const Text& section);
// Replace one section, keeping the others; the file is UTF-16 LE with BOM and hidden, as Windows writes it.
void writeScripts(const Text& sectionDir,const Text& file,const Text& section,const std::vector<GpoScript>& scripts);
Text scriptsFolder(const Text& sectionDir,const Text& section); // <sectionDir>\Scripts\<Startup|Shutdown|Logon|Logoff>
}
