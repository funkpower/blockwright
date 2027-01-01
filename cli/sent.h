#pragma once
#include "blockwright/ansi.h"
#include "blockwright/project.h"
#include "blockwright/target.h"

namespace bwcli {

// Every cell's colours as the nearest of mIRC 0-15 (irc::fold16).
void foldTo16(bw::AnsiDocument& doc);

// A project as IRC text sends it: its composite as the editor saves it
// (toAnsi), except that under the IRC or Micron target an RGB colour is sent
// as it is, not folded by iCE, and, under any target, in `colours` 16 as
// the nearest of mIRC 0-15 (irc::sentCell, irc::fold16).
bw::AnsiDocument sentDocument(const bw::project::Project& p, bw::IrcColours colours = bw::IrcColours::Mirc99);

} // namespace bwcli
