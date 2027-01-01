// #453: the app's Open of a flat file and its Open Reference Image read
// through one handle checked by fstat (bw::readRegular), not QFile, whose
// open of a FIFO waits for a writer.

#include "document.h"
#include "main_window.h"

#include "fifo_guard.h"

#include <catch2/catch_test_macros.hpp>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QTemporaryDir>

#include <filesystem>
#include <string>

#if defined(__unix__) || defined(__APPLE__)
#include <sys/stat.h>
#include <unistd.h>
#endif

using namespace bw;

TEST_CASE("app opens a .irc as IRC text, keeps its colours past 15 and saves it as IRC text", "[app][io][irc]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QByteArray text = "\x03" "52,53ab\x03" "04,02c\x03\n";
    for (const char* name : {"piece.irc", "PIECE.IRC", "piece.txt"}) {
        const QString path = dir.filePath(QString::fromLatin1(name));
        QFile f(path);
        REQUIRE(f.open(QIODevice::WriteOnly));
        REQUIRE(f.write(text) == text.size());
        f.close();
        INFO(name);
        AnsiDocument doc;
        QString error;
        bool readIrc = false;
        REQUIRE(Document::read(path, &doc, &error, std::nullopt, TxtAs::Sniff, &readIrc));
        CHECK(readIrc);
        CHECK(doc.canvas.at(0, 0).ch == Glyph(U'a'));
        CHECK_FALSE(doc.canvas.at(0, 0).fg.isIndexed());
        CHECK_FALSE(doc.canvas.at(0, 0).bg.isIndexed());

        // through the window: untitled IRC document, and Export IRC Text
        // writes the bytes it read
        MainWindow w;
        REQUIRE(w.openFile(path, &error));
        CHECK(w.document()->path().isEmpty());
        CHECK(w.document()->target() == Target::Irc);
        const QString out = dir.filePath(QStringLiteral("out-") + QString::fromLatin1(name));
        REQUIRE(w.exportIrcText(out, &error));
        QFile o(out);
        REQUIRE(o.open(QIODevice::ReadOnly));
        const QByteArray written = o.readAll();
        CHECK(written.contains(",53ab"));
        CHECK_FALSE(written.contains("\x1b"));
        // the encoder's own bytes read and write as themselves
        const QString again = dir.filePath(QStringLiteral("again-") + QString::fromLatin1(name));
        QFile a(again);
        REQUIRE(a.open(QIODevice::WriteOnly));
        a.write(written);
        a.close();
        MainWindow w2;
        REQUIRE(w2.openFile(again, &error));
        const QString out2 = dir.filePath(QStringLiteral("out2-") + QString::fromLatin1(name));
        REQUIRE(w2.exportIrcText(out2, &error));
        QFile o2(out2);
        REQUIRE(o2.open(QIODevice::ReadOnly));
        CHECK(o2.readAll() == written);
        // the source is untouched
        QFile s(path);
        REQUIRE(s.open(QIODevice::ReadOnly));
        CHECK(s.readAll() == text);
    }
}

namespace {
QByteArray slurp(const QString& path) {
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray("<unreadable>");
}
void spit(const QString& path, const QByteArray& bytes) {
    QFile f(path);
    REQUIRE(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    f.write(bytes);
}
} // namespace

TEST_CASE("Save and Save As refuse a .irc or .txt name and write nothing", "[app][io][irc]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QByteArray text = "\x03" "04,02ab\x03\n";
    for (const char* name : {"piece.irc", "PIECE.Irc", "piece.txt"}) {
        const QString path = dir.filePath(QString::fromLatin1(name));
        spit(path, text);
        MainWindow w;
        QString error;
        REQUIRE(w.openFile(path, &error));
        REQUIRE(w.document()->path().isEmpty());
        CHECK_FALSE(w.saveFile(path, &error, true));
        CHECK(error.contains(QStringLiteral("Export IRC Text")));
        CHECK(slurp(path) == text);
        // a name that never existed gets nothing written either
        const QString fresh = dir.filePath(QStringLiteral("fresh-") + QString::fromLatin1(name));
        CHECK_FALSE(w.saveFile(fresh, &error, true));
        CHECK_FALSE(QFileInfo::exists(fresh));
    }
}
