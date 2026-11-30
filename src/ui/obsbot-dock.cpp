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

#include "obsbot-dock.hpp"
#include "../plugin/camera-manager.hpp"
#include "../plugin/source-mapping.hpp"

#include <obs-frontend-api.h>
#include <obs-module.h>

#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSlider>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace obsbot {

namespace {

constexpr int kTickMs = 100;
constexpr int kLabelRefreshTicks = 20;

QString T(const char *key)
{
	return QString::fromUtf8(obs_module_text(key));
}

QString qs(const std::string &s)
{
	return QString::fromStdString(s);
}

struct ImageControlDef {
	Control control;
	const char *labelKey;
};

/* Focus and white balance get their own rows next to their auto checkboxes. */
const ImageControlDef kImageControls[] = {
	{Control::BacklightCompensation, "OBSBOT.Image.ExposureCompensation"},
	{Control::Brightness, "OBSBOT.Image.Brightness"},
	{Control::Contrast, "OBSBOT.Image.Contrast"},
	{Control::Saturation, "OBSBOT.Image.Saturation"},
	{Control::Sharpness, "OBSBOT.Image.Sharpness"},
	{Control::Hue, "OBSBOT.Image.Hue"},
	{Control::Gain, "OBSBOT.Image.Gain"},
};

QString degreesText(int32_t value, int32_t unitsPerDegree)
{
	const double degrees = unitsPerDegree > 0 ? static_cast<double>(value) / unitsPerDegree : value;
	return QString::number(degrees, 'f', std::fabs(degrees) < 10.0 && unitsPerDegree > 1 ? 1 : 0) +
	       QString::fromUtf8("\xC2\xB0");
}

int percentOfRange(int32_t value, const ControlRange &range)
{
	if (range.max <= range.min)
		return 0;
	return static_cast<int>(std::lround(100.0 * (value - range.min) / (range.max - range.min)));
}

} // namespace

/* ---- PresetButton ------------------------------------------------------- */

PresetButton::PresetButton(int slot, QWidget *parent) : QPushButton(parent), slot_(slot)
{
	setMinimumWidth(36);
	setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
}

void PresetButton::mouseReleaseEvent(QMouseEvent *event)
{
	const bool inside = rect().contains(event->position().toPoint());
	const bool left = event->button() == Qt::LeftButton;
	const bool save = (event->modifiers() & Qt::ControlModifier) != 0;
	QPushButton::mouseReleaseEvent(event);
	if (inside && left && isEnabled()) {
		if (save)
			emit saveRequested(slot_);
		else
			emit recallRequested(slot_);
	}
}

void PresetButton::contextMenuEvent(QContextMenuEvent *event)
{
	if (!isEnabled())
		return;
	QMenu menu(this);
	QAction *save = menu.addAction(T("OBSBOT.Preset.SaveHere"));
	QAction *rename = menu.addAction(T("OBSBOT.Preset.Rename"));
	QAction *clear = menu.addAction(T("OBSBOT.Preset.Clear"));
	QAction *chosen = menu.exec(event->globalPos());
	if (chosen == save)
		emit saveRequested(slot_);
	else if (chosen == rename)
		emit renameRequested(slot_);
	else if (chosen == clear)
		emit clearRequested(slot_);
}

/* ---- CollapsibleSection ------------------------------------------------- */

CollapsibleSection::CollapsibleSection(const QString &title, QWidget *parent) : QWidget(parent)
{
	auto *layout = new QVBoxLayout(this);
	layout->setContentsMargins(0, 0, 0, 0);
	layout->setSpacing(2);

	header_ = new QToolButton(this);
	header_->setText(title);
	header_->setCheckable(true);
	header_->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
	header_->setArrowType(Qt::RightArrow);
	header_->setAutoRaise(true);
	header_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
	layout->addWidget(header_);

	content_ = new QWidget(this);
	contentLayout_ = new QVBoxLayout(content_);
	contentLayout_->setContentsMargins(12, 0, 0, 4);
	layout->addWidget(content_);
	content_->setVisible(false);

	connect(header_, &QToolButton::toggled, this, [this](bool expanded) { setExpanded(expanded); });
}

void CollapsibleSection::setExpanded(bool expanded)
{
	QSignalBlocker block(header_);
	header_->setChecked(expanded);
	header_->setArrowType(expanded ? Qt::DownArrow : Qt::RightArrow);
	content_->setVisible(expanded);
}

/* ---- ObsbotDock ---------------------------------------------------------- */

ObsbotDock::ObsbotDock(QWidget *parent) : QWidget(parent)
{
	buildUi();
	connect(&timer_, &QTimer::timeout, this, &ObsbotDock::onTick);
	timer_.start(kTickMs);
	onTick();
}

ObsbotDock::~ObsbotDock()
{
	timer_.stop();
	if (auto camera = current()) {
		camera->stopMove();
		camera->stopZoom();
	}
}

std::shared_ptr<CameraController> ObsbotDock::current() const
{
	if (currentKey_.empty())
		return nullptr;
	return CameraManager::instance().find(currentKey_);
}

QPushButton *ObsbotDock::makeMoveButton(const QString &text, const char *tooltipKey, float pan, float tilt)
{
	auto *button = new QPushButton(text, this);
	button->setToolTip(T(tooltipKey));
	button->setMinimumSize(34, 30);
	button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
	connect(button, &QPushButton::pressed, this, [this, pan, tilt] {
		if (auto camera = current())
			camera->startMove(pan, tilt);
	});
	connect(button, &QPushButton::released, this, [this] {
		if (auto camera = current())
			camera->stopMove();
	});
	moveButtons_.push_back(button);
	return button;
}

void ObsbotDock::buildUi()
{
	auto *outer = new QVBoxLayout(this);
	outer->setContentsMargins(4, 4, 4, 4);
	outer->setSpacing(4);

	/* Camera selector */
	auto *top = new QHBoxLayout();
	cameraCombo_ = new QComboBox(this);
	cameraCombo_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
	cameraCombo_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
	cameraCombo_->setMinimumContentsLength(12);
	cameraCombo_->setToolTip(T("OBSBOT.Dock.CameraTooltip"));
	top->addWidget(cameraCombo_, 1);

	refreshButton_ = new QToolButton(this);
	refreshButton_->setText(QString::fromUtf8("\xE2\x9F\xB3")); /* ⟳ */
	refreshButton_->setToolTip(T("OBSBOT.Dock.Rescan"));
	top->addWidget(refreshButton_);

	menuButton_ = new QToolButton(this);
	menuButton_->setText(QString::fromUtf8("\xE2\x8B\xAF")); /* ⋯ */
	menuButton_->setPopupMode(QToolButton::InstantPopup);
	auto *menu = new QMenu(menuButton_);
	showAllAction_ = menu->addAction(T("OBSBOT.Dock.ShowAll"));
	showAllAction_->setCheckable(true);
	QAction *renameAction = menu->addAction(T("OBSBOT.Dock.RenameCamera"));
	QAction *diagnosticsAction = menu->addAction(T("OBSBOT.Dock.Diagnostics"));
	menuButton_->setMenu(menu);
	top->addWidget(menuButton_);
	outer->addLayout(top);

	statusLabel_ = new QLabel(this);
	statusLabel_->setWordWrap(true);
	statusLabel_->setTextFormat(Qt::PlainText);
	outer->addWidget(statusLabel_);

	/* Everything else scrolls so the dock can be made small. */
	auto *scroll = new QScrollArea(this);
	scroll->setWidgetResizable(true);
	scroll->setFrameShape(QFrame::NoFrame);
	scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	body_ = new QWidget(scroll);
	auto *bodyLayout = new QVBoxLayout(body_);
	bodyLayout->setContentsMargins(0, 0, 0, 0);
	bodyLayout->setSpacing(6);
	bodyLayout->addWidget(buildPtzSection());
	bodyLayout->addWidget(buildPresetSection());
	bodyLayout->addWidget(buildImageSection());
	bodyLayout->addWidget(buildAdvancedSection());
	bodyLayout->addStretch(1);
	scroll->setWidget(body_);
	outer->addWidget(scroll, 1);

	connect(cameraCombo_, &QComboBox::activated, this, [this](int index) {
		const QVariant data = cameraCombo_->itemData(index);
		if (data.isValid())
			selectCamera(data.toString().toStdString());
	});
	connect(refreshButton_, &QToolButton::clicked, this, [] { CameraManager::instance().requestRefresh(); });
	connect(showAllAction_, &QAction::toggled, this,
		[](bool show) { CameraManager::instance().setShowAllCameras(show); });
	connect(renameAction, &QAction::triggered, this, [this] {
		auto camera = current();
		if (!camera)
			return;
		bool ok = false;
		const QString name = QInputDialog::getText(this, T("OBSBOT.Dock.RenameCamera"),
							   T("OBSBOT.Dock.RenamePrompt"), QLineEdit::Normal,
							   qs(camera->settings().nickname), &ok);
		if (ok) {
			camera->setNickname(name.trimmed().toStdString());
			refreshCameraLabels();
		}
	});
	connect(diagnosticsAction, &QAction::triggered, this, [this] {
		if (auto camera = current()) {
			camera->logDiagnostics();
			showTemporaryStatus(T("OBSBOT.Dock.DiagnosticsWritten"));
		}
	});
}

QWidget *ObsbotDock::buildPtzSection()
{
	auto *box = new QGroupBox(T("OBSBOT.Group.PanTiltZoom"), this);
	auto *layout = new QVBoxLayout(box);

	auto *row = new QHBoxLayout();
	auto *grid = new QGridLayout();
	grid->setSpacing(3);
	const float d = 0.7071f;
	grid->addWidget(makeMoveButton(QString::fromUtf8("\xE2\x86\x96"), "OBSBOT.Button.UpLeft", -d, d), 0, 0);
	grid->addWidget(makeMoveButton(QString::fromUtf8("\xE2\x96\xB2"), "OBSBOT.Button.TiltUp", 0, 1), 0, 1);
	grid->addWidget(makeMoveButton(QString::fromUtf8("\xE2\x86\x97"), "OBSBOT.Button.UpRight", d, d), 0, 2);
	grid->addWidget(makeMoveButton(QString::fromUtf8("\xE2\x97\x80"), "OBSBOT.Button.PanLeft", -1, 0), 1, 0);
	homeButton_ = new QPushButton(QString::fromUtf8("\xE2\x8C\x82"), this); /* ⌂ */
	homeButton_->setToolTip(T("OBSBOT.Button.Home"));
	homeButton_->setMinimumSize(34, 30);
	homeButton_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
	grid->addWidget(homeButton_, 1, 1);
	grid->addWidget(makeMoveButton(QString::fromUtf8("\xE2\x96\xB6"), "OBSBOT.Button.PanRight", 1, 0), 1, 2);
	grid->addWidget(makeMoveButton(QString::fromUtf8("\xE2\x86\x99"), "OBSBOT.Button.DownLeft", -d, -d), 2, 0);
	grid->addWidget(makeMoveButton(QString::fromUtf8("\xE2\x96\xBC"), "OBSBOT.Button.TiltDown", 0, -1), 2, 1);
	grid->addWidget(makeMoveButton(QString::fromUtf8("\xE2\x86\x98"), "OBSBOT.Button.DownRight", d, -d), 2, 2);
	row->addLayout(grid, 3);

	auto *zoom = new QVBoxLayout();
	zoomInButton_ = new QPushButton("+", this);
	zoomInButton_->setToolTip(T("OBSBOT.Button.ZoomIn"));
	zoomSlider_ = new QSlider(Qt::Vertical, this);
	zoomSlider_->setToolTip(T("OBSBOT.Zoom"));
	zoomSlider_->setMinimumHeight(60);
	zoomOutButton_ = new QPushButton(QString::fromUtf8("\xE2\x88\x92"), this);
	zoomOutButton_->setToolTip(T("OBSBOT.Button.ZoomOut"));
	zoom->addWidget(zoomInButton_);
	zoom->addWidget(zoomSlider_, 1, Qt::AlignHCenter);
	zoom->addWidget(zoomOutButton_);
	row->addLayout(zoom, 1);
	layout->addLayout(row);

	auto *speedRow = new QHBoxLayout();
	speedRow->addWidget(new QLabel(T("OBSBOT.Speed"), this));
	speedSlider_ = new QSlider(Qt::Horizontal, this);
	speedSlider_->setRange(kSpeedMin, kSpeedMax);
	speedSlider_->setToolTip(T("OBSBOT.SpeedTooltip"));
	speedRow->addWidget(speedSlider_, 1);
	speedValue_ = new QLabel(this);
	speedValue_->setMinimumWidth(36);
	speedRow->addWidget(speedValue_);
	layout->addLayout(speedRow);

	auto *actions = new QHBoxLayout();
	trackingButton_ = new QPushButton(T("OBSBOT.AiTracking"), this);
	trackingButton_->setCheckable(true);
	trackingButton_->setToolTip(T("OBSBOT.AiTrackingTooltip"));
	privacyButton_ = new QPushButton(T("OBSBOT.Privacy"), this);
	privacyButton_->setCheckable(true);
	privacyButton_->setToolTip(T("OBSBOT.PrivacyTooltip"));
	actions->addWidget(trackingButton_);
	actions->addWidget(privacyButton_);
	layout->addLayout(actions);

	connect(homeButton_, &QPushButton::clicked, this, [this] {
		if (auto camera = current())
			camera->home();
	});
	connect(zoomInButton_, &QPushButton::pressed, this, [this] {
		if (auto camera = current())
			camera->startZoom(1);
	});
	connect(zoomOutButton_, &QPushButton::pressed, this, [this] {
		if (auto camera = current())
			camera->startZoom(-1);
	});
	for (QPushButton *button : {zoomInButton_, zoomOutButton_}) {
		connect(button, &QPushButton::released, this, [this] {
			if (auto camera = current())
				camera->stopZoom();
		});
	}
	connect(zoomSlider_, &QSlider::valueChanged, this, [this](int value) {
		if (auto camera = current())
			camera->setZoom(value);
	});
	connect(speedSlider_, &QSlider::valueChanged, this, [this](int value) {
		speedValue_->setText(QString::number(value) + "%");
		if (auto camera = current())
			camera->setSpeed(value);
	});
	connect(trackingButton_, &QPushButton::clicked, this, [this](bool checked) {
		if (auto camera = current())
			camera->setTracking(checked);
	});
	connect(privacyButton_, &QPushButton::clicked, this, [this](bool checked) {
		if (auto camera = current())
			camera->setPrivacy(checked);
	});
	return box;
}

QWidget *ObsbotDock::buildPresetSection()
{
	auto *box = new QGroupBox(T("OBSBOT.Group.Presets"), this);
	auto *layout = new QVBoxLayout(box);
	auto *grid = new QGridLayout();
	grid->setSpacing(3);
	for (int slot = 0; slot < kPresetCount; slot++) {
		auto *button = new PresetButton(slot, this);
		presetButtons_[static_cast<size_t>(slot)] = button;
		grid->addWidget(button, slot / 5, slot % 5);

		connect(button, &PresetButton::recallRequested, this, [this](int s) {
			if (auto camera = current())
				camera->recallPreset(s);
		});
		connect(button, &PresetButton::saveRequested, this, [this](int s) {
			if (auto camera = current())
				camera->savePreset(s);
		});
		connect(button, &PresetButton::clearRequested, this, [this](int s) {
			if (auto camera = current())
				camera->clearPreset(s);
		});
		connect(button, &PresetButton::renameRequested, this, [this](int s) {
			auto camera = current();
			if (!camera)
				return;
			bool ok = false;
			const QString name = QInputDialog::getText(
				this, T("OBSBOT.Preset.Rename"), T("OBSBOT.Preset.RenamePrompt"), QLineEdit::Normal,
				qs(camera->settings().presets[static_cast<size_t>(s)].name), &ok);
			if (ok)
				camera->renamePreset(s, name.trimmed().toStdString());
		});
	}
	layout->addLayout(grid);
	auto *hint = new QLabel(T("OBSBOT.Preset.Hint"), this);
	hint->setWordWrap(true);
	hint->setEnabled(false);
	layout->addWidget(hint);
	return box;
}

void ObsbotDock::SliderRow::setVisible(bool visible)
{
	label->setVisible(visible);
	slider->setVisible(visible);
	value->setVisible(visible);
}

void ObsbotDock::addSliderRow(QGridLayout *grid, int row, Control control, const char *labelKey)
{
	SliderRow r;
	r.label = new QLabel(T(labelKey), this);
	r.slider = new QSlider(Qt::Horizontal, this);
	r.slider->setMinimumWidth(60);
	r.value = new QLabel(this);
	r.value->setMinimumWidth(36);
	r.value->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
	grid->addWidget(r.label, row, 0);
	grid->addWidget(r.slider, row, 1);
	grid->addWidget(r.value, row, 2);

	QLabel *valueLabel = r.value;
	connect(r.slider, &QSlider::valueChanged, this, [this, control, valueLabel](int value) {
		valueLabel->setText(QString::number(value));
		if (auto camera = current())
			camera->setControl(control, value);
	});
	sliders_[control] = r;
}

QWidget *ObsbotDock::buildImageSection()
{
	auto *section = new CollapsibleSection(T("OBSBOT.Group.Image"), this);
	QVBoxLayout *layout = section->contentLayout();

	auto *grid = new QGridLayout();
	grid->setColumnStretch(1, 1);
	grid->setHorizontalSpacing(8);
	int row = 0;
	autoFocusCheck_ = new QCheckBox(T("OBSBOT.Image.AutoFocus"), this);
	grid->addWidget(autoFocusCheck_, row++, 0, 1, 3);
	addSliderRow(grid, row++, Control::Focus, "OBSBOT.Image.Focus");
	autoWhiteBalanceCheck_ = new QCheckBox(T("OBSBOT.Image.AutoWhiteBalance"), this);
	grid->addWidget(autoWhiteBalanceCheck_, row++, 0, 1, 3);
	addSliderRow(grid, row++, Control::WhiteBalance, "OBSBOT.Image.WhiteBalance");
	for (const ImageControlDef &def : kImageControls)
		addSliderRow(grid, row++, def.control, def.labelKey);
	layout->addLayout(grid);

	antiFlickerRow_ = new QWidget(this);
	auto *flicker = new QHBoxLayout(antiFlickerRow_);
	flicker->setContentsMargins(0, 0, 0, 0);
	flicker->addWidget(new QLabel(T("OBSBOT.Image.AntiFlicker"), antiFlickerRow_));
	antiFlickerCombo_ = new QComboBox(antiFlickerRow_);
	antiFlickerCombo_->addItem(T("OBSBOT.Image.AntiFlicker.Off"), 0);
	antiFlickerCombo_->addItem("50 Hz", 1);
	antiFlickerCombo_->addItem("60 Hz", 2);
	antiFlickerCombo_->addItem(T("OBSBOT.Image.AntiFlicker.Auto"), 3);
	flicker->addWidget(antiFlickerCombo_, 1);
	layout->addWidget(antiFlickerRow_);

	auto *reset = new QPushButton(T("OBSBOT.Image.Reset"), this);
	layout->addWidget(reset);

	connect(autoFocusCheck_, &QCheckBox::toggled, this, [this](bool on) {
		if (auto camera = current())
			camera->setControl(Control::AutoFocus, on ? 1 : 0);
	});
	connect(autoWhiteBalanceCheck_, &QCheckBox::toggled, this, [this](bool on) {
		if (auto camera = current())
			camera->setControl(Control::AutoWhiteBalance, on ? 1 : 0);
	});
	connect(antiFlickerCombo_, &QComboBox::activated, this, [this](int index) {
		if (auto camera = current())
			camera->setControl(Control::PowerLineFrequency, antiFlickerCombo_->itemData(index).toInt());
	});
	connect(reset, &QPushButton::clicked, this, [this] {
		auto camera = current();
		if (!camera)
			return;
		const CameraState st = camera->state();
		for (const Control c : {Control::AutoFocus, Control::AutoWhiteBalance})
			if (st.supports(c))
				camera->setControl(c, st.range(c).def);
		for (const ImageControlDef &def : kImageControls) {
			if (st.supports(def.control))
				camera->setControl(def.control, st.range(def.control).def);
		}
	});
	return section;
}

QWidget *ObsbotDock::buildAdvancedSection()
{
	auto *section = new CollapsibleSection(T("OBSBOT.Group.Advanced"), this);
	QVBoxLayout *layout = section->contentLayout();

	auto *form = new QFormLayout();
	nicknameEdit_ = new QLineEdit(this);
	nicknameEdit_->setPlaceholderText(T("OBSBOT.Advanced.NicknamePlaceholder"));
	form->addRow(T("OBSBOT.Advanced.Nickname"), nicknameEdit_);

	moveModeCombo_ = new QComboBox(this);
	moveModeCombo_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
	moveModeCombo_->setMinimumContentsLength(8);
	moveModeCombo_->addItem(T("OBSBOT.Advanced.MoveMode.Step"), static_cast<int>(MoveMode::Step));
	moveModeCombo_->addItem(T("OBSBOT.Advanced.MoveMode.Smooth"), static_cast<int>(MoveMode::Smooth));
	moveModeCombo_->setToolTip(T("OBSBOT.Advanced.MoveModeTooltip"));
	form->addRow(T("OBSBOT.Advanced.MoveMode"), moveModeCombo_);

	protocolCombo_ = new QComboBox(this);
	protocolCombo_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
	protocolCombo_->setMinimumContentsLength(8);
	protocolCombo_->addItem(T("OBSBOT.Advanced.Protocol.Auto"), static_cast<int>(ProtocolSetting::Auto));
	protocolCombo_->addItem(T("OBSBOT.Advanced.Protocol.Off"), static_cast<int>(ProtocolSetting::Off));
	protocolCombo_->addItem(T("OBSBOT.Advanced.Protocol.Legacy"), static_cast<int>(ProtocolSetting::Legacy));
	protocolCombo_->addItem(T("OBSBOT.Advanced.Protocol.Modern"), static_cast<int>(ProtocolSetting::Modern));
	protocolCombo_->setToolTip(T("OBSBOT.Advanced.ProtocolTooltip"));
	form->addRow(T("OBSBOT.Advanced.Protocol"), protocolCombo_);
	layout->addLayout(form);

	pauseTrackingCheck_ = new QCheckBox(T("OBSBOT.Advanced.PauseTracking"), this);
	invertPanCheck_ = new QCheckBox(T("OBSBOT.Advanced.InvertPan"), this);
	invertTiltCheck_ = new QCheckBox(T("OBSBOT.Advanced.InvertTilt"), this);
	layout->addWidget(pauseTrackingCheck_);
	layout->addWidget(invertPanCheck_);
	layout->addWidget(invertTiltCheck_);

	experimentalBox_ = new QGroupBox(T("OBSBOT.Group.Experimental"), this);
	auto *exp = new QVBoxLayout(experimentalBox_);
	hdrCheck_ = new QCheckBox(T("OBSBOT.Experimental.Hdr"), experimentalBox_);
	faceAeCheck_ = new QCheckBox(T("OBSBOT.Experimental.FaceAe"), experimentalBox_);
	sleepCheck_ = new QCheckBox(T("OBSBOT.Experimental.Sleep"), experimentalBox_);
	exp->addWidget(hdrCheck_);
	exp->addWidget(faceAeCheck_);
	exp->addWidget(sleepCheck_);
	auto *expHint = new QLabel(T("OBSBOT.Experimental.Hint"), experimentalBox_);
	expHint->setWordWrap(true);
	expHint->setEnabled(false);
	exp->addWidget(expHint);
	layout->addWidget(experimentalBox_);

	infoLabel_ = new QLabel(this);
	infoLabel_->setWordWrap(true);
	infoLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse);
	layout->addWidget(infoLabel_);

	auto *diagnostics = new QPushButton(T("OBSBOT.Dock.Diagnostics"), this);
	layout->addWidget(diagnostics);

	connect(nicknameEdit_, &QLineEdit::editingFinished, this, [this] {
		auto camera = current();
		const std::string name = nicknameEdit_->text().trimmed().toStdString();
		if (camera && camera->settings().nickname != name) {
			camera->setNickname(name);
			refreshCameraLabels();
		}
	});
	connect(moveModeCombo_, &QComboBox::activated, this, [this](int index) {
		if (auto camera = current())
			camera->setMoveMode(static_cast<MoveMode>(moveModeCombo_->itemData(index).toInt()));
	});
	connect(protocolCombo_, &QComboBox::activated, this, [this](int index) {
		if (auto camera = current())
			camera->setProtocolSetting(
				static_cast<ProtocolSetting>(protocolCombo_->itemData(index).toInt()));
	});
	connect(pauseTrackingCheck_, &QCheckBox::toggled, this, [this](bool on) {
		if (auto camera = current())
			camera->setPauseTrackingOnMove(on);
	});
	auto invert = [this] {
		if (auto camera = current())
			camera->setInvert(invertPanCheck_->isChecked(), invertTiltCheck_->isChecked());
	};
	connect(invertPanCheck_, &QCheckBox::toggled, this, invert);
	connect(invertTiltCheck_, &QCheckBox::toggled, this, invert);
	connect(hdrCheck_, &QCheckBox::toggled, this, [this](bool on) {
		if (auto camera = current())
			camera->setHdr(on);
	});
	connect(faceAeCheck_, &QCheckBox::toggled, this, [this](bool on) {
		if (auto camera = current())
			camera->setFaceAe(on);
	});
	connect(sleepCheck_, &QCheckBox::toggled, this, [this](bool on) {
		if (auto camera = current())
			camera->setSleep(on);
	});
	connect(diagnostics, &QPushButton::clicked, this, [this] {
		if (auto camera = current()) {
			camera->logDiagnostics();
			showTemporaryStatus(T("OBSBOT.Dock.DiagnosticsWritten"));
		}
	});
	return section;
}

/* ---- updates ------------------------------------------------------------ */

void ObsbotDock::showTemporaryStatus(const QString &text)
{
	statusOverride_ = text;
	statusOverrideTicks_ = 5000 / kTickMs;
	statusLabel_->setText(text);
}

void ObsbotDock::onTick()
{
	if (statusOverrideTicks_ > 0 && --statusOverrideTicks_ == 0)
		cameraVersion_ = 0;

	CameraManager &manager = CameraManager::instance();
	if (manager.listVersion() != listVersion_) {
		listVersion_ = manager.listVersion();
		rebuildCameraList();
		cameraVersion_ = 0;
	}

	if (++ticks_ % kLabelRefreshTicks == 0)
		refreshCameraLabels();

	auto camera = current();
	const uint64_t version = camera ? camera->version() : 0;
	if (version != cameraVersion_ || !camera) {
		const bool force = cameraVersion_ == 0;
		cameraVersion_ = version;
		syncFromState(force);
	}
}

void ObsbotDock::rebuildCameraList()
{
	CameraManager &manager = CameraManager::instance();
	const auto cameras = manager.cameras();

	{
		QSignalBlocker block(cameraCombo_);
		cameraCombo_->clear();
		for (const auto &camera : cameras)
			cameraCombo_->addItem(qs(camera->displayName()), qs(camera->key()));
		if (cameras.empty())
			cameraCombo_->addItem(T("OBSBOT.Dock.NoCameras"));
		cameraCombo_->setEnabled(!cameras.empty());

		QSignalBlocker blockAction(showAllAction_);
		showAllAction_->setChecked(manager.showAllCameras());
	}

	std::string wanted = currentKey_;
	auto exists = [&](const std::string &key) {
		return std::any_of(cameras.begin(), cameras.end(), [&](const auto &c) { return c->key() == key; });
	};
	if (wanted.empty() || !exists(wanted))
		wanted = manager.selectedCamera();
	if (wanted.empty() || !exists(wanted))
		wanted = cameras.empty() ? std::string() : cameras.front()->key();

	refreshCameraLabels();
	if (wanted != currentKey_)
		selectCamera(wanted);
	else {
		const int index = cameraCombo_->findData(qs(wanted));
		QSignalBlocker block(cameraCombo_);
		cameraCombo_->setCurrentIndex(std::max(index, 0));
	}
}

void ObsbotDock::refreshCameraLabels()
{
	const auto cameras = CameraManager::instance().cameras();
	std::vector<QString> labels;
	labels.reserve(cameras.size());
	for (const auto &camera : cameras) {
		QString label = qs(camera->displayName());
		const auto sources = sourcesUsingCamera(camera->info());
		if (!sources.empty()) {
			QStringList names;
			for (const auto &s : sources)
				names << qs(s);
			label += QString::fromUtf8(" \xE2\x80\x94 ") + names.join(", ");
		}
		labels.push_back(label);
	}

	/* Disambiguate identical cameras that no source uses yet. */
	for (size_t i = 0; i < labels.size(); i++) {
		int duplicates = 0, ordinal = 0;
		for (size_t j = 0; j < labels.size(); j++) {
			if (labels[j] == labels[i]) {
				duplicates++;
				if (j < i)
					ordinal++;
			}
		}
		if (duplicates > 1)
			labels[i] += QString(" #%1").arg(ordinal + 1);
	}

	for (size_t i = 0; i < cameras.size(); i++) {
		const int index = cameraCombo_->findData(qs(cameras[i]->key()));
		if (index < 0)
			continue;
		QString label = labels[i];
		if (!cameras[i]->state().present)
			label += " (" + T("OBSBOT.Status.Disconnected") + ")";
		if (cameraCombo_->itemText(index) != label)
			cameraCombo_->setItemText(index, label);
		const DeviceInfo info = cameras[i]->info();
		cameraCombo_->setItemData(index, qs(info.location.empty() ? info.path : info.location),
					  Qt::ToolTipRole);
	}
}

void ObsbotDock::selectCamera(const std::string &key)
{
	if (auto previous = current()) {
		previous->stopMove();
		previous->stopZoom();
	}
	currentKey_ = key;
	if (!key.empty())
		CameraManager::instance().setSelectedCamera(key);
	const int index = cameraCombo_->findData(qs(key));
	if (index >= 0) {
		QSignalBlocker block(cameraCombo_);
		cameraCombo_->setCurrentIndex(index);
	}
	cameraVersion_ = 0;
	syncFromState(true);
}

void ObsbotDock::setControlsEnabled(bool enabled)
{
	body_->setEnabled(enabled);
}

void ObsbotDock::syncFromState(bool force)
{
	auto camera = current();
	if (!camera) {
		setControlsEnabled(false);
		statusLabel_->setText(T("OBSBOT.Dock.NoCameraHint"));
		infoLabel_->clear();
		return;
	}

	const CameraState st = camera->state();
	const CameraSettings set = camera->settings();
	const DeviceInfo info = camera->info();
	setControlsEnabled(st.connected);

	/* Status line */
	QString status;
	if (!st.present)
		status = T("OBSBOT.Status.Disconnected");
	else if (!st.connected)
		status = T("OBSBOT.Status.CannotControl") + " " + qs(st.error);
	else {
		status = T("OBSBOT.Status.Connected");
		if (st.hasPanTilt())
			status += QString("  \xC2\xB7  ") + T("OBSBOT.Pan") + " " +
				  degreesText(st.value(Control::Pan), st.unitsPerDegree) + "  " + T("OBSBOT.Tilt") +
				  " " + degreesText(st.value(Control::Tilt), st.unitsPerDegree);
		if (st.supports(Control::Zoom))
			status += QString("  \xC2\xB7  ") + T("OBSBOT.Zoom") + " " +
				  QString::number(percentOfRange(st.value(Control::Zoom), st.range(Control::Zoom))) +
				  "%";
	}
	if (statusOverrideTicks_ > 0)
		status = statusOverride_;
	if (force || statusLabel_->text() != status)
		statusLabel_->setText(status);

	/* Pan / tilt / zoom */
	for (QPushButton *button : moveButtons_)
		button->setEnabled(st.hasPanTilt());
	homeButton_->setEnabled(st.hasPanTilt());
	privacyButton_->setEnabled(st.hasPanTilt());
	const bool hasZoom = st.supports(Control::Zoom);
	zoomInButton_->setEnabled(hasZoom);
	zoomOutButton_->setEnabled(hasZoom);
	zoomSlider_->setEnabled(hasZoom);
	if (hasZoom && !zoomSlider_->isSliderDown()) {
		QSignalBlocker block(zoomSlider_);
		const ControlRange &r = st.range(Control::Zoom);
		zoomSlider_->setRange(r.min, r.max);
		zoomSlider_->setSingleStep(r.step);
		zoomSlider_->setValue(st.value(Control::Zoom));
	}
	if (!speedSlider_->isSliderDown()) {
		QSignalBlocker block(speedSlider_);
		speedSlider_->setValue(set.speed);
	}
	speedValue_->setText(QString::number(set.speed) + "%");

	trackingButton_->setVisible(st.trackingAvailable);
	{
		QSignalBlocker block(trackingButton_);
		trackingButton_->setChecked(st.tracking == 1);
	}
	trackingButton_->setText(st.tracking < 0 ? T("OBSBOT.AiTracking") + " (?)" : T("OBSBOT.AiTracking"));
	{
		QSignalBlocker block(privacyButton_);
		privacyButton_->setChecked(st.privacy);
	}

	/* Presets */
	for (int slot = 0; slot < kPresetCount; slot++) {
		PresetButton *button = presetButtons_[static_cast<size_t>(slot)];
		const Preset &p = set.presets[static_cast<size_t>(slot)];
		QString text = QString::number(slot + 1);
		if (p.valid && !p.name.empty())
			text += " " + qs(p.name);
		const QString elided = button->fontMetrics().elidedText(text, Qt::ElideRight, 90);
		if (button->text() != elided)
			button->setText(elided);
		/* A widget stylesheet, because OBS themes override fonts set with setFont(). */
		const QString style = p.valid ? QStringLiteral("font-weight: bold;") : QString();
		if (button->styleSheet() != style)
			button->setStyleSheet(style);
		button->setToolTip(p.valid ? (p.name.empty() ? T("OBSBOT.Preset.Saved") : qs(p.name)) + "\n" +
						     T("OBSBOT.Preset.Hint")
					   : T("OBSBOT.Preset.EmptyTooltip"));
		button->setEnabled(st.hasPanTilt() || st.supports(Control::Zoom));
	}

	/* Image controls */
	for (auto &kv : sliders_) {
		const Control c = kv.first;
		SliderRow &row = kv.second;
		row.setVisible(st.supports(c));
		if (!st.supports(c) || row.slider->isSliderDown())
			continue;
		const ControlRange &r = st.range(c);
		QSignalBlocker block(row.slider);
		row.slider->setRange(r.min, r.max);
		row.slider->setSingleStep(r.step);
		row.slider->setPageStep(std::max(r.step, (r.max - r.min) / 10));
		row.slider->setValue(st.value(c));
		row.value->setText(QString::number(st.value(c)));
	}
	autoFocusCheck_->setVisible(st.supports(Control::AutoFocus));
	autoWhiteBalanceCheck_->setVisible(st.supports(Control::AutoWhiteBalance));
	{
		QSignalBlocker a(autoFocusCheck_), b(autoWhiteBalanceCheck_);
		autoFocusCheck_->setChecked(st.value(Control::AutoFocus) != 0);
		autoWhiteBalanceCheck_->setChecked(st.value(Control::AutoWhiteBalance) != 0);
	}
	if (sliders_.count(Control::Focus))
		sliders_[Control::Focus].slider->setEnabled(!st.supports(Control::AutoFocus) ||
							    st.value(Control::AutoFocus) == 0);
	if (sliders_.count(Control::WhiteBalance))
		sliders_[Control::WhiteBalance].slider->setEnabled(!st.supports(Control::AutoWhiteBalance) ||
								   st.value(Control::AutoWhiteBalance) == 0);
	antiFlickerRow_->setVisible(st.supports(Control::PowerLineFrequency));
	if (st.supports(Control::PowerLineFrequency)) {
		QSignalBlocker block(antiFlickerCombo_);
		const ControlRange &r = st.range(Control::PowerLineFrequency);
		for (int i = 0; i < antiFlickerCombo_->count(); i++) {
			const int v = antiFlickerCombo_->itemData(i).toInt();
			const bool allowed = v >= r.min && v <= r.max;
			auto *model = antiFlickerCombo_->model();
			model->setData(model->index(i, 0), allowed ? QVariant() : QVariant(0), Qt::UserRole - 1);
		}
		const int index = antiFlickerCombo_->findData(st.value(Control::PowerLineFrequency));
		if (index >= 0)
			antiFlickerCombo_->setCurrentIndex(index);
	}

	/* Advanced */
	if (force || !nicknameEdit_->hasFocus()) {
		QSignalBlocker block(nicknameEdit_);
		if (nicknameEdit_->text() != qs(set.nickname))
			nicknameEdit_->setText(qs(set.nickname));
		nicknameEdit_->setPlaceholderText(qs(camera->modelName()));
	}
	{
		QSignalBlocker a(moveModeCombo_), b(protocolCombo_), c(pauseTrackingCheck_), d(invertPanCheck_),
			e(invertTiltCheck_);
		moveModeCombo_->setCurrentIndex(std::max(moveModeCombo_->findData(static_cast<int>(set.moveMode)), 0));
		protocolCombo_->setCurrentIndex(std::max(protocolCombo_->findData(static_cast<int>(set.protocol)), 0));
		pauseTrackingCheck_->setChecked(set.pauseTrackingOnMove);
		invertPanCheck_->setChecked(set.invertPan);
		invertTiltCheck_->setChecked(set.invertTilt);
	}
	pauseTrackingCheck_->setVisible(st.trackingAvailable);

	experimentalBox_->setVisible(st.hdrAvailable || st.faceAeAvailable || st.sleepAvailable);
	hdrCheck_->setVisible(st.hdrAvailable);
	faceAeCheck_->setVisible(st.faceAeAvailable);
	sleepCheck_->setVisible(st.sleepAvailable);
	{
		QSignalBlocker a(hdrCheck_), b(faceAeCheck_), c(sleepCheck_);
		hdrCheck_->setChecked(st.hdr == 1);
		faceAeCheck_->setChecked(st.faceAe == 1);
		sleepCheck_->setChecked(st.asleep == 1);
	}

	QString infoText = QString("%1 (USB %2:%3)\n")
				   .arg(qs(camera->modelName()))
				   .arg(info.vendorId, 4, 16, QChar('0'))
				   .arg(info.productId, 4, 16, QChar('0'));
	infoText += T("OBSBOT.Info.Location") + " " + qs(info.location) + "\n";
	if (st.connected) {
		infoText += T("OBSBOT.Info.Backend") + " " + qs(st.backend) + "\n";
		infoText += T("OBSBOT.Info.Protocol") + " " + qs(protocolFamilyName(st.protocol)) + "\n";
		infoText += T("OBSBOT.Info.SpeedControl") + " " +
			    (st.relative.panTilt ? T("OBSBOT.Info.Yes") : T("OBSBOT.Info.No"));
	}
	if (infoLabel_->text() != infoText)
		infoLabel_->setText(infoText);
}

/* ---- registration -------------------------------------------------------- */

void registerObsbotDock()
{
	auto *dock = new ObsbotDock();
	if (!obs_frontend_add_dock_by_id("obsbot-control-dock", obs_module_text("OBSBOT.Dock.Title"), dock))
		delete dock;
}

} // namespace obsbot
