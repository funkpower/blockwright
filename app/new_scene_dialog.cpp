#include "new_scene_dialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

#include <algorithm>

namespace bw {

NewSceneDialog::NewSceneDialog(QWidget* parent) : QDialog(parent) {
    setObjectName(QStringLiteral("newSceneDialog"));
    setWindowTitle(tr("New from Scene"));
    auto* layout = new QVBoxLayout(this);
    auto* form = new QFormLayout;
    layout->addLayout(form);

    time_ = new QComboBox;
    time_->setObjectName(QStringLiteral("newSceneTime"));
    time_->addItem(tr("Dawn"), int(sceneStarter::Time::Dawn));
    time_->addItem(tr("Day"), int(sceneStarter::Time::Day));
    time_->addItem(tr("Dusk"), int(sceneStarter::Time::Dusk));
    time_->addItem(tr("Night"), int(sceneStarter::Time::Night));
    time_->setCurrentIndex(3);
    auto* timeLabel = new QLabel(tr("&Time of day:"));
    timeLabel->setBuddy(time_);
    form->addRow(timeLabel, time_);

    width_ = new QComboBox;
    width_->setObjectName(QStringLiteral("newSceneWidth"));
    width_->addItem(tr("80 columns"), 80);
    width_->addItem(tr("120 columns"), 120);
    auto* widthLabel = new QLabel(tr("&Width:"));
    widthLabel->setBuddy(width_);
    form->addRow(widthLabel, width_);

    rows_ = new QSpinBox;
    rows_->setObjectName(QStringLiteral("newSceneRows"));
    rows_->setRange(sceneStarter::kMinRows, sceneStarter::kMaxRows);
    rows_->setValue(25);
    auto* rowsLabel = new QLabel(tr("&Rows:"));
    rowsLabel->setBuddy(rows_);
    form->addRow(rowsLabel, rows_);

    horizon_ = new QSpinBox;
    horizon_->setObjectName(QStringLiteral("newSceneHorizon"));
    horizon_->setToolTip(tr("The first row below the sky: ground and water start here, trees and mountains stand on it"));
    auto* horizonLabel = new QLabel(tr("&Horizon row:"));
    horizonLabel->setBuddy(horizon_);
    form->addRow(horizonLabel, horizon_);

    const auto band = [&](const char* name, const QString& text) {
        auto* box = new QCheckBox(text);
        box->setObjectName(QString::fromLatin1(name));
        layout->addWidget(box);
        return box;
    };
    sky_ = band("newSceneSky", tr("&Sky"));
    sunMoon_ = band("newSceneSunMoon", tr("Sun or &moon"));
    stars_ = band("newSceneStars", tr("S&tars"));
    mountains_ = band("newSceneMountains", tr("Mo&untains"));
    treeLines_ = band("newSceneTreeLines", tr("Tree &lines (far, mid and near)"));
    ground_ = band("newSceneGround", tr("&Ground"));
    water_ = band("newSceneWater", tr("&Water"));

    buttons_ = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    layout->addWidget(buttons_);
    connect(buttons_, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons_, &QDialogButtonBox::rejected, this, &QDialog::reject);

    const auto bands = sceneStarter::defaultBands(sceneStarter::Time::Night);
    sky_->setChecked(bands.sky);
    sunMoon_->setChecked(bands.sunMoon);
    stars_->setChecked(bands.stars);
    mountains_->setChecked(bands.mountains);
    treeLines_->setChecked(bands.treeLines);
    ground_->setChecked(bands.ground);
    water_->setChecked(bands.water);
    rowsChanged();

    connect(time_, &QComboBox::currentIndexChanged, this, &NewSceneDialog::timeChanged);
    connect(rows_, &QSpinBox::valueChanged, this, &NewSceneDialog::rowsChanged);
    connect(horizon_, &QSpinBox::valueChanged, this, [this] {
        if (!settingHorizon_)
            horizonSet_ = true;
    });
    for (QCheckBox* box : {sky_, sunMoon_, stars_, mountains_, treeLines_, ground_, water_})
        connect(box, &QCheckBox::toggled, this, &NewSceneDialog::refresh);
    refresh();
}

sceneStarter::Options NewSceneDialog::options() const {
    sceneStarter::Options o;
    o.time = sceneStarter::Time(time_->currentData().toInt());
    o.width = width_->currentData().toInt();
    o.rows = rows_->value();
    o.horizon = horizon_->value();
    o.bands = {.sky = sky_->isChecked(),
               .sunMoon = sunMoon_->isChecked(),
               .stars = stars_->isChecked(),
               .mountains = mountains_->isChecked(),
               .treeLines = treeLines_->isChecked(),
               .ground = ground_->isChecked(),
               .water = water_->isChecked()};
    return o;
}

void NewSceneDialog::timeChanged() {
    // Stars start checked at dusk and night only; the rest stay as they are.
    stars_->setChecked(sceneStarter::defaultBands(sceneStarter::Time(time_->currentData().toInt())).stars);
}

void NewSceneDialog::rowsChanged() {
    const int rows = rows_->value();
    settingHorizon_ = true;
    horizon_->setRange(1, rows - 1);
    if (!horizonSet_)
        horizon_->setValue(sceneStarter::defaultHorizon(rows));
    settingHorizon_ = false;
}

void NewSceneDialog::refresh() {
    // OK needs a band to build.
    const bool any = sky_->isChecked() || sunMoon_->isChecked() || stars_->isChecked() || mountains_->isChecked() ||
                     treeLines_->isChecked() || ground_->isChecked() || water_->isChecked();
    buttons_->button(QDialogButtonBox::Ok)->setEnabled(any);
}

} // namespace bw
