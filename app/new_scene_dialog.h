#pragma once
// File > New from Scene… (PLAN §12, Scene Starter): the time of day, the
// canvas's size, the horizon row and which bands to start with. OK hands
// the choices to sceneStarter::build (scene_starter.h).

#include "blockwright/scene_starter.h"

#include <QDialog>

class QCheckBox;
class QComboBox;
class QDialogButtonBox;
class QSpinBox;

namespace bw {

class NewSceneDialog : public QDialog {
    Q_OBJECT
public:
    // Starts at a night scene on an 80x25 canvas, the horizon about two
    // thirds down and every band but the sun or moon's stars as
    // sceneStarter::defaultBands says.
    explicit NewSceneDialog(QWidget* parent = nullptr);

    // What the dialog shows now.
    sceneStarter::Options options() const;

    QComboBox* timeBox() const { return time_; }
    QComboBox* widthBox() const { return width_; }
    QSpinBox* rowsBox() const { return rows_; }
    QSpinBox* horizonBox() const { return horizon_; }
    QCheckBox* skyCheck() const { return sky_; }
    QCheckBox* sunMoonCheck() const { return sunMoon_; }
    QCheckBox* starsCheck() const { return stars_; }
    QCheckBox* mountainsCheck() const { return mountains_; }
    QCheckBox* treeLinesCheck() const { return treeLines_; }
    QCheckBox* groundCheck() const { return ground_; }
    QCheckBox* waterCheck() const { return water_; }
    QCheckBox* smokeCheck() const { return smoke_; }
    QCheckBox* fireCheck() const { return fire_; }
    QCheckBox* figuresCheck() const { return figures_; }
    QDialogButtonBox* buttons() const { return buttons_; }

private:
    void timeChanged();
    void rowsChanged();
    void refresh();

    QComboBox* time_ = nullptr;
    QComboBox* width_ = nullptr;
    QSpinBox* rows_ = nullptr;
    QSpinBox* horizon_ = nullptr;
    QCheckBox* sky_ = nullptr;
    QCheckBox* sunMoon_ = nullptr;
    QCheckBox* stars_ = nullptr;
    QCheckBox* mountains_ = nullptr;
    QCheckBox* treeLines_ = nullptr;
    QCheckBox* ground_ = nullptr;
    QCheckBox* water_ = nullptr;
    QCheckBox* smoke_ = nullptr;
    QCheckBox* fire_ = nullptr;
    QCheckBox* figures_ = nullptr;
    QDialogButtonBox* buttons_ = nullptr;
    // The horizon follows the rows until the user sets it.
    bool horizonSet_ = false;
    // The horizon the user set, kept while the rows are too few to show it.
    int horizonWanted_ = 0;
    // The user's Standing figures tick, kept while the rows are too few for it.
    bool figuresWanted_ = false;
    bool settingHorizon_ = false;
};

} // namespace bw
