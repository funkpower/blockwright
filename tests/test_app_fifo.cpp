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

namespace {

std::filesystem::path native(const QString& p) { return std::filesystem::path(QFile::encodeName(p).toStdString()); }

// Document::read's refusal of `path`, or "(read)".
std::string openRefusal(const QString& path) {
    AnsiDocument doc;
    QString error;
    return Document::read(path, &doc, &error) ? std::string("(read)") : error.toStdString();
}

} // namespace

TEST_CASE("Open refuses a FIFO or a directory at a flat file's path promptly and still opens a file", "[app][io]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString plain = dir.filePath(QStringLiteral("x.ans"));
    {
        QFile f(plain);
        REQUIRE(f.open(QIODevice::WriteOnly));
        f.write("\x1b[0;31mhi\x1b[0m\r\n");
    }
    CHECK(openRefusal(plain) == "(read)");
    const QString folder = dir.filePath(QStringLiteral("d.ans"));
    REQUIRE(QDir().mkdir(folder));
    CHECK(openRefusal(folder) == "it is a directory");
    const QString missing = dir.filePath(QStringLiteral("nope.ans"));
    // a missing or unreadable file in the system's words, as QFile gave them
    CHECK(openRefusal(missing) == "No such file or directory");
#if defined(__unix__) || defined(__APPLE__)
    const QString fifo = dir.filePath(QStringLiteral("pipe.ans"));
    REQUIRE(::mkfifo(QFile::encodeName(fifo).constData(), 0600) == 0);
    CHECK(bwtest::within(native(fifo), [&] { return openRefusal(fifo); }) ==
          "it is a FIFO, not a regular file");
    CHECK(openRefusal(QStringLiteral("/dev/null")) == "it is a device, not a regular file");
    const QString locked = dir.filePath(QStringLiteral("locked.ans"));
    QFile::copy(plain, locked);
    REQUIRE(QFile::setPermissions(locked, QFileDevice::Permissions()));
    if (::access(QFile::encodeName(locked).constData(), R_OK) != 0)
        CHECK(openRefusal(locked) == "Permission denied");
    // and through the window, as File > Open does it, on this thread
    MainWindow w;
    QString error;
    {
        bwtest::FifoUnblocker guard(native(fifo));
        CHECK_FALSE(w.document()->load(fifo, &error));
        CHECK_FALSE(guard.unblocked());
    }
    CHECK(error.toStdString() == "it is a FIFO, not a regular file");
#endif
}

TEST_CASE("Open Reference Image refuses a FIFO or a directory promptly and still opens a picture", "[app][io]") {
    MainWindow w;
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    QString error;
    const QString folder = dir.filePath(QStringLiteral("d.png"));
    REQUIRE(QDir().mkdir(folder));
    CHECK_FALSE(w.loadReferenceImage(folder, &error));
    CHECK(error.toStdString() == "it is a directory");
    CHECK_FALSE(w.loadReferenceImage(dir.filePath(QStringLiteral("nope.png")), &error));
    CHECK(error.toStdString() == "No such file or directory");
#if defined(__unix__) || defined(__APPLE__)
    const QString fifo = dir.filePath(QStringLiteral("pipe.png"));
    REQUIRE(::mkfifo(QFile::encodeName(fifo).constData(), 0600) == 0);
    {
        bwtest::FifoUnblocker guard(native(fifo));
        CHECK_FALSE(w.loadReferenceImage(fifo, &error));
        CHECK_FALSE(guard.unblocked());
    }
    CHECK(error.toStdString() == "it is a FIFO, not a regular file");
#endif
    QImage red(16, 8, QImage::Format_RGB32);
    red.fill(Qt::red);
    const QString png = dir.filePath(QStringLiteral("ref.png"));
    REQUIRE(red.save(png));
    CHECK(w.loadReferenceImage(png, &error));
}

TEST_CASE("app opens an empty .irc or .txt as a blank IRC document and still refuses an empty .ans", "[app][io][irc]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    for (const char* name : {"empty.irc", "empty.txt"}) {
        const QString path = dir.filePath(QString::fromLatin1(name));
        QFile f(path);
        REQUIRE(f.open(QIODevice::WriteOnly));
        f.close();
        AnsiDocument doc;
        QString error;
        bool readIrc = false;
        INFO(name);
        CHECK(Document::read(path, &doc, &error, std::nullopt, TxtAs::Sniff, &readIrc));
        INFO(error.toStdString());
        CHECK(error.isEmpty());
        CHECK(readIrc);
        CHECK(doc.canvas.width() == 80);
        CHECK(doc.canvas.height() == 1);
    }
    const QString ans = dir.filePath(QStringLiteral("empty.ans"));
    QFile f(ans);
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.close();
    CHECK(openRefusal(ans) == "the file is empty");
}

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

TEST_CASE("a .irc always opens untitled: plain text and spaces as IRC text, ESC [ as art", "[app][io][irc]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    struct Case {
        QByteArray content;
        bool asIrc;
    };
    for (const Case& c : {Case{"hello\n", true}, Case{"   \n", true}, Case{"\x1b[31mhi\x1b[0m\n", false}}) {
        const QString path = dir.filePath(QStringLiteral("plain.irc"));
        spit(path, c.content);
        INFO(c.content.toStdString());
        MainWindow w;
        QString error;
        REQUIRE(w.openFile(path, &error));
        CHECK(w.document()->path().isEmpty());
        CHECK((w.document()->target() == Target::Irc) == c.asIrc);
        // Ctrl+S asks where (no dialog here: saveFile to its own name refuses)
        CHECK_FALSE(w.saveFile(path, &error, true));
        CHECK(slurp(path) == c.content);
    }
}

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

TEST_CASE("File > Open lists .irc files", "[app][io][irc]") {
    const QStringList filters = openNameFilters();
    CHECK(filters.constFirst().contains(QStringLiteral("*.irc")));
    bool ircFilterHasIrc = false;
    for (const QString& fl : filters)
        if (fl.startsWith(QStringLiteral("IRC text")))
            ircFilterHasIrc = fl.contains(QStringLiteral("*.irc"));
    CHECK(ircFilterHasIrc);
}

TEST_CASE("a BOM then IRC codes reads as IRC text", "[app][io][irc]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("bom.irc"));
    spit(path, "\xEF\xBB\xBF\x03" "52,53ab\x03\n");
    AnsiDocument doc;
    QString error;
    bool readIrc = false;
    REQUIRE(Document::read(path, &doc, &error, std::nullopt, TxtAs::Sniff, &readIrc));
    CHECK(readIrc);
    CHECK(doc.canvas.at(0, 0).ch == Glyph(U'a'));
}

TEST_CASE("app opens a .txt or .irc of only newlines, CRLF or a BOM as a blank IRC document", "[app][io][irc]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    int n = 0;
    for (const char* ext : {".txt", ".irc"})
        for (const QByteArray content :
             {QByteArray("\n"), QByteArray("\r\n"), QByteArray("\r\n\r\n"), QByteArray("\xEF\xBB\xBF"),
              QByteArray("\xEF\xBB\xBF\r\n")}) {
            const QString path = dir.filePath(QString::number(n++) + QString::fromLatin1(ext));
            QFile f(path);
            REQUIRE(f.open(QIODevice::WriteOnly));
            REQUIRE(f.write(content) == content.size());
            f.close();
            INFO(path.toStdString());
            AnsiDocument doc;
            QString error;
            bool readIrc = false;
            CHECK(Document::read(path, &doc, &error, std::nullopt, TxtAs::Sniff, &readIrc));
            INFO(error.toStdString());
            CHECK(readIrc);
            CHECK(doc.canvas.width() == 80);
        }
    // an .ans of a newline is not IRC text
    const QString ans = dir.filePath(QStringLiteral("nl.ans"));
    QFile f(ans);
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write("\n");
    f.close();
    AnsiDocument doc;
    QString error;
    bool readIrc = true;
    Document::read(ans, &doc, &error, std::nullopt, TxtAs::Sniff, &readIrc);
    CHECK_FALSE(readIrc);
}
