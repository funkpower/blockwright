#include "preferences.h"

#include "settings.h"
#include "font_scanner.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFile>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTabWidget>
#include <QVBoxLayout>

#include <filesystem>
#include <optional>

namespace bw {

namespace {

std::filesystem::path fspath(const QString& p) { return std::filesystem::path(QFile::encodeName(p).toStdString()); }

QString qpath(const std::filesystem::path& p) { return QFile::decodeName(QByteArray::fromStdString(p.string())); }

// A path under the folder as the list shows it: relative to the folder.
QString shown(const FontCatalogue& c, const std::filesystem::path& p) {
    const std::filesystem::path rel = p.lexically_relative(c.folder);
    return qpath(rel.empty() ? p : rel);
}

QString homeFolder(const QString& home) {
    return !home.isNull() ? home : !testing::home.isNull() ? testing::home : QDir::homePath();
}

// The stored setting with ~ expanded; nullopt when there is none, or when it
// is relative (older settings), which leaves the default in use.
std::optional<QString> storedFontsFolder(const QString& home) {
    const auto s = appSettings();
    if (!s->contains(QLatin1String(kFontsFolderKey)))
        return std::nullopt;
    const QString stored = s->value(QLatin1String(kFontsFolderKey)).toString().trimmed();
    const FontsFolderPath r = resolveFontsFolder(stored, home);
    if (r.problem == FontsFolderPath::Problem::Relative)
        return std::nullopt;
    return QDir::cleanPath(qpath(r.path));
}

} // namespace

FontsFolderPath resolveFontsFolder(const QString& text, const QString& home) {
    return resolveFontsFolder(fspath(text.trimmed()), fspath(homeFolder(home)));
}

QString fontsFolderSetting(const QString& home) {
    if (const auto stored = storedFontsFolder(home))
        return *stored;
    const QString path = QDir(homeFolder(home)).filePath(QStringLiteral("tdfiglet/fonts"));
    return QDir(path).exists() ? path : QString();
}

bool fontsFolderIsDefault() {
    return !storedFontsFolder({}) && !fontsFolderSetting().isEmpty();
}

void setFontsFolderSetting(const QString& folder) {
    appSettings()->setValue(QLatin1String(kFontsFolderKey), folder);
}

Target defaultTargetSetting() {
    const QString name = appSettings()->value(QLatin1String(kDefaultTargetKey)).toString();
    return parseTarget(name.toStdString()).value_or(Target::Ansi);
}

void setDefaultTargetSetting(Target target) {
    // ANSI, the default, is kept as no entry, as a shortcut left at its keys.
    if (target == Target::Ansi)
        appSettings()->remove(QLatin1String(kDefaultTargetKey));
    else
        appSettings()->setValue(QLatin1String(kDefaultTargetKey), QString::fromLatin1(targetName(target).data()));
}

std::shared_ptr<const FontCatalogue> loadFontsFolder(const QString& folder) {
    if (folder.isEmpty())
        return nullptr;
    return std::make_shared<const FontCatalogue>(bw::scanFontsFolder(fspath(folder)));
}

PreferencesDialog::PreferencesDialog(const QString& folder, std::shared_ptr<const FontCatalogue> catalogue,
                                     QWidget* parent)
    : QDialog(parent) {
    setWindowTitle(tr("Preferences"));
    folder_ = new QLineEdit(folder.trimmed(), this);
    initialText_ = folder_->text();
    initialFolder_ = fontsFolder();
    folder_->setPlaceholderText(tr("None"));
    browse_ = new QPushButton(tr("&Browse..."), this);
    clear_ = new QPushButton(tr("C&lear"), this);
    auto* row = new QHBoxLayout;
    row->addWidget(folder_, 1);
    row->addWidget(browse_);
    row->addWidget(clear_);
    default_ = new QLabel(tr("Default: ~/tdfiglet/fonts"), this);
    default_->setObjectName(QStringLiteral("fontsDefault"));
    default_->setVisible(fontsFolderIsDefault() && folder == fontsFolderSetting());
    summary_ = new QLabel(this);
    summary_->setWordWrap(true);
    list_ = new QPlainTextEdit(this);
    list_->setReadOnly(true);
    list_->setLineWrapMode(QPlainTextEdit::NoWrap);
    buttons_ = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);

    auto* fonts = new QWidget(this);
    fonts->setObjectName(QStringLiteral("fontsPage"));
    auto* form = new QFormLayout;
    // A label of its own with the line edit as its buddy, so the & is Alt+F
    // and not shown: addRow(QString, QLayout*) makes one with no buddy.
    auto* folderLabel = new QLabel(tr("&Fonts folder:"), fonts);
    folderLabel->setBuddy(folder_);
    form->addRow(folderLabel, row);
    auto* page = new QVBoxLayout(fonts);
    page->addLayout(form);
    page->addWidget(default_);
    page->addWidget(summary_);
    page->addWidget(list_, 1);
    pages_ = new QTabWidget(this);
    pages_->setObjectName(QStringLiteral("preferencesPages"));
    pages_->addTab(fonts, tr("Fonts"));
    auto* documents = new QWidget(this);
    documents->setObjectName(QStringLiteral("documentsPage"));
    target_ = new QComboBox(documents);
    target_->setObjectName(QStringLiteral("defaultTarget"));
    target_->addItem(tr("ANSI (.ans)"), int(Target::Ansi));
    target_->addItem(tr("IRC"), int(Target::Irc));
    target_->addItem(tr("Micron (NomadNet)"), int(Target::Micron));
    target_->setCurrentIndex(target_->findData(int(defaultTargetSetting())));
    target_->setToolTip(tr("What File > New and a new canvas offer: the 16 colours an .ans holds, IRC's 99, or a Micron page's"));
    auto* docForm = new QFormLayout(documents);
    docForm->addRow(tr("&Target for new documents:"), target_);
    pages_->addTab(documents, tr("Documents"));
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(pages_, 1);
    layout->addWidget(buttons_);
    resize(560, 480);

    connect(folder_, &QLineEdit::textChanged, this, [this] { updateOk(); });
    connect(folder_, &QLineEdit::editingFinished, this, [this] { rescan(); });
    connect(browse_, &QPushButton::clicked, this, [this] {
        const QString dir = QFileDialog::getExistingDirectory(this, tr("Fonts Folder"), fontsFolder());
        if (!dir.isEmpty()) {
            folderChosen_ = true;
            folder_->setText(dir);
            rescan();
        }
    });
    connect(clear_, &QPushButton::clicked, this, [this] {
        folderChosen_ = true;
        folder_->clear();
        rescan();
    });
    connect(buttons_, &QDialogButtonBox::accepted, this, [this] {
        rescan(true);  // a folder typed and not yet left, or fonts added to it since
        if (okAllowed())
            accept();
    });
    connect(buttons_, &QDialogButtonBox::rejected, this, &QDialog::reject);

    scanner_ = new FontScanner(this);
    connect(scanner_, &FontScanner::changed, this, [this] {
        catalogue_ = scanner_->catalogue();
        showCatalogue();
    });
    scanned_ = fontsFolder();
    problem_ = resolveFontsFolder(fontsFolder()).problem;
    updateOk();
    if (catalogue && problem_ == FontsFolderPath::Problem::None) {
        catalogue_ = std::move(catalogue);
        showCatalogue();
    } else {
        rescan(true);
    }
}

void PreferencesDialog::addPage(QWidget* page, const QString& title) { pages_->addTab(page, title); }

QString PreferencesDialog::fontsFolder() const {
    const QString text = folder_->text().trimmed();
    const FontsFolderPath r = resolveFontsFolder(text);
    return r.problem == FontsFolderPath::Problem::Relative ? text : QDir::cleanPath(qpath(r.path));
}

bool PreferencesDialog::okAllowed() const {
    // A folder kept from before that has gone since doesn't keep the other
    // pages from being saved; one typed, chosen or edited has to be there.
    return resolveFontsFolder(fontsFolder()).problem == FontsFolderPath::Problem::None ||
           (!folderChosen_ && folder_->text().trimmed() == initialText_);
}

void PreferencesDialog::updateOk() { buttons_->button(QDialogButtonBox::Ok)->setEnabled(okAllowed()); }

bool PreferencesDialog::fontsFolderChanged() const {
    return folderChosen_ || fontsFolder() != initialFolder_;
}

Target PreferencesDialog::defaultTarget() const { return Target(target_->currentData().toInt()); }

void PreferencesDialog::rescan(bool always) {
    if (!always && fontsFolder() == scanned_)
        return;
    scanned_ = fontsFolder();
    default_->setVisible(fontsFolderIsDefault() && scanned_ == fontsFolderSetting());
    problem_ = resolveFontsFolder(scanned_).problem;
    updateOk();
    // a folder that can't be read is not scanned: start() with none cancels
    // an older scan and clears its catalogue
    scanner_->start(problem_ == FontsFolderPath::Problem::None ? scanned_ : QString());
}

bool PreferencesDialog::scanning() const { return scanner_->scanning(); }

void PreferencesDialog::showCatalogue() {
    if (problem_ != FontsFolderPath::Problem::None) {
        summary_->setText(problem_ == FontsFolderPath::Problem::Relative
                              ? tr("Not a full path: use an absolute path or ~/…")
                              : tr("No such folder: %1").arg(QDir::toNativeSeparators(scanned_)));
        list_->clear();
        return;
    }
    if (scanning()) {
        summary_->setText(tr("Scanning fonts…"));
        list_->clear();
        return;
    }
    if (!catalogue_) {
        summary_->setText(tr("No fonts folder: text layers can use the bundled faces and the fonts a project holds."));
        list_->clear();
        return;
    }
    const FontCatalogue& c = *catalogue_;
    // spelled out: no translator is loaded to pick %n's plural
    QString summary = c.fonts.size() == 1 ? tr("1 TheDraw font") : tr("%1 TheDraw fonts").arg(c.fonts.size());
    if (c.rejected.size() == 1)
        summary += tr("; 1 file not read");
    else if (!c.rejected.empty())
        summary += tr("; %1 files not read").arg(c.rejected.size());
    summary_->setText(summary);
    QStringList lines;
    for (const FontCatalogue::Font& f : c.fonts)
        lines << QString::fromStdString(f.ref.name) + QStringLiteral("\t") + shown(c, f.file);
    for (const FontCatalogue::Rejected& r : c.rejected)
        lines << tr("Not read: %1: %2").arg(shown(c, r.file), QString::fromStdString(r.reason));
    list_->setPlainText(lines.join(QLatin1Char('\n')));
}

} // namespace bw
