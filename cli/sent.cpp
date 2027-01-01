#include "sent.h"

#include "blockwright/composite.h"
#include "blockwright/irc.h"

namespace bwcli {

void foldTo16(bw::AnsiDocument& doc) {
    for (int y = 0; y < doc.canvas.height(); ++y)
        for (int x = 0; x < doc.canvas.width(); ++x) {
            bw::Cell& c = doc.canvas.at(x, y);
            c.fg = bw::irc::fold16(c.fg);
            c.bg = bw::irc::fold16(c.bg);
        }
}

bw::AnsiDocument sentDocument(const bw::project::Project& p, bw::IrcColours colours) {
    bw::AnsiDocument doc = bw::project::toAnsi(p);
    if (bw::richTarget(p.target)) {
        bw::CompositeOptions o;
        o.ice = p.ice;
        doc.canvas = bw::irc::sentCanvas(bw::flatten(p.layers, o), p.ice, p.target, colours);
    } else if (colours == bw::IrcColours::Mirc16) {
        // toAnsi keeps an RGB foreground, which the encoder would send as
        // the nearest of the 99
        foldTo16(doc);
    }
    return doc;
}

} // namespace bwcli
