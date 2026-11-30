/*
OBSBOT Camera Control for OBS
Copyright (C) 2026 G-Rowell

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License along
with this program. If not, see <https://www.gnu.org/licenses/>
*/

#pragma once

#include "../core/camera-controller.hpp"

#include <QPushButton>
#include <QTimer>
#include <QWidget>

#include <array>
#include <map>
#include <memory>
#include <string>

class QAction;
class QCheckBox;
class QComboBox;
class QGridLayout;
class QGroupBox;
class QLabel;
class QLineEdit;
class QSlider;
class QToolButton;
class QVBoxLayout;

namespace obsbot {

void registerObsbotDock();

/* Preset button: click recalls, Ctrl+click or the context menu saves. */
class PresetButton : public QPushButton {
	Q_OBJECT
public:
	PresetButton(int slot, QWidget *parent);
	int slot() const { return slot_; }

signals:
	void recallRequested(int slot);
	void saveRequested(int slot);
	void renameRequested(int slot);
	void clearRequested(int slot);

protected:
	void mouseReleaseEvent(QMouseEvent *event) override;
	void contextMenuEvent(QContextMenuEvent *event) override;

private:
	int slot_;
};

/* A titled section that can be expanded and collapsed. */
class CollapsibleSection : public QWidget {
	Q_OBJECT
public:
	CollapsibleSection(const QString &title, QWidget *parent);
	QVBoxLayout *contentLayout() const { return contentLayout_; }
	void setExpanded(bool expanded);

private:
	QToolButton *header_;
	QWidget *content_;
	QVBoxLayout *contentLayout_;
};

class ObsbotDock : public QWidget {
	Q_OBJECT
public:
	explicit ObsbotDock(QWidget *parent = nullptr);
	~ObsbotDock() override;

private:
	struct SliderRow {
		QLabel *label = nullptr;
		QSlider *slider = nullptr;
		QLabel *value = nullptr;
		void setVisible(bool visible);
	};

	void buildUi();
	QWidget *buildPtzSection();
	QWidget *buildPresetSection();
	QWidget *buildImageSection();
	QWidget *buildAdvancedSection();
	void addSliderRow(QGridLayout *grid, int row, Control control, const char *labelKey);
	QPushButton *makeMoveButton(const QString &text, const char *tooltipKey, float pan, float tilt);

	void onTick();
	void rebuildCameraList();
	void refreshCameraLabels();
	void selectCamera(const std::string &key);
	void syncFromState(bool force);
	void setControlsEnabled(bool enabled);
	void showTemporaryStatus(const QString &text);
	std::shared_ptr<CameraController> current() const;

	QTimer timer_;
	uint64_t listVersion_ = 0;
	uint64_t cameraVersion_ = 0;
	std::string currentKey_;
	int ticks_ = 0;
	QString statusOverride_;
	int statusOverrideTicks_ = 0;

	QComboBox *cameraCombo_ = nullptr;
	QToolButton *refreshButton_ = nullptr;
	QToolButton *menuButton_ = nullptr;
	QAction *showAllAction_ = nullptr;
	QLabel *statusLabel_ = nullptr;
	QWidget *body_ = nullptr;

	std::vector<QPushButton *> moveButtons_;
	QPushButton *homeButton_ = nullptr;
	QPushButton *zoomInButton_ = nullptr;
	QPushButton *zoomOutButton_ = nullptr;
	QSlider *zoomSlider_ = nullptr;
	QSlider *speedSlider_ = nullptr;
	QLabel *speedValue_ = nullptr;
	QPushButton *trackingButton_ = nullptr;
	QPushButton *privacyButton_ = nullptr;

	std::array<PresetButton *, kPresetCount> presetButtons_{};

	std::map<Control, SliderRow> sliders_;
	QCheckBox *autoFocusCheck_ = nullptr;
	QCheckBox *autoWhiteBalanceCheck_ = nullptr;
	QComboBox *antiFlickerCombo_ = nullptr;
	QWidget *antiFlickerRow_ = nullptr;

	QLineEdit *nicknameEdit_ = nullptr;
	QComboBox *moveModeCombo_ = nullptr;
	QComboBox *protocolCombo_ = nullptr;
	QCheckBox *pauseTrackingCheck_ = nullptr;
	QCheckBox *invertPanCheck_ = nullptr;
	QCheckBox *invertTiltCheck_ = nullptr;
	QGroupBox *experimentalBox_ = nullptr;
	QCheckBox *hdrCheck_ = nullptr;
	QCheckBox *faceAeCheck_ = nullptr;
	QCheckBox *sleepCheck_ = nullptr;
	QLabel *infoLabel_ = nullptr;
};

} // namespace obsbot
