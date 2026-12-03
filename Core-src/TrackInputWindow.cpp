/*
 * TrackInputWindow - см. TrackInputWindow.h. Не компилировалось и не проверялось на Haiku.
 */
#include <Box.h>
#include <Button.h>
#include <CheckBox.h>
#include <GroupLayout.h>
#include <GroupView.h>
#include <LayoutBuilder.h>
#include <Menu.h>
#include <MenuField.h>
#include <MenuItem.h>
#include <MessageRunner.h>
#include <PopUpMenu.h>
#include <Slider.h>
#include <StringView.h>
#include <View.h>

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <vector>

#include "AudioRecorder.h"
#include "CommonPool.h"
#include "Globals.h"
#include "HwMonitor.h"
#include "Mixer.h"
#include "Preferences.h"
#include "Tracks.h"
#include "TrackInputWindow.h"

#define MSG_TI_SOURCE	'tiso'
#define MSG_TI_GAIN		'tiga'
#define MSG_TI_TEST		'tite'
#define MSG_TI_MONITOR	'timo'
#define MSG_TI_OUTPUT	'tiou'
#define MSG_TI_TICK		'titk'
#define MSG_TI_TRACK	'titr'

static TrackInputWindow *sInstance = NULL;

// Ползунок усиления 0..150 %: риски через 25 %, длинная на 100 % (как в Haiku Softphone).
class InGainSlider : public BSlider {
public:
	InGainSlider(const char *name, const char *label, BMessage *msg)
		: BSlider(name, label, msg, 0, 150, B_HORIZONTAL, B_TRIANGLE_THUMB)
	{
		fText[0] = 0;
		SetHashMarks(B_HASH_MARKS_BOTTOM);		// свои риски рисуем в DrawHashMarks, но место под них нужно
		SetHashMarkCount(7);
	}
	virtual const char *UpdateText() const
	{
		snprintf(fText, sizeof(fText), "%d%%", (int)Value());
		return fText;
	}
	virtual void DrawHashMarks()
	{
		BRect bar = BarFrame();
		const float half = ThumbFrame().Width() / 2;
		const float left = bar.left + half;
		const float width = bar.Width() - 2 * half;
		SetHighColor(tint_color(ui_color(B_CONTROL_TEXT_COLOR), B_LIGHTEN_1_TINT));
		for (int v = 0; v <= 150; v += 25) {
			const float x = floorf(left + width * v / 150.0f) + 0.5f;
			const float len = (v == 100) ? 8.0f : 3.0f;
			StrokeLine(BPoint(x, bar.bottom + 3), BPoint(x, bar.bottom + 3 + len));
		}
	}
private:
	mutable char fText[16];
};

// Индикатор уровня: зелёный, жёлтый (выше -18 дБ), красный (выше -6 дБ), после пика плавно спадает.
class InLevelView : public BView {
public:
	InLevelView() : BView("level", B_WILL_DRAW), fLevel(0.0f)
	{
		SetViewColor(B_TRANSPARENT_COLOR);
		SetExplicitMinSize(BSize(60, 12));
		SetExplicitMaxSize(BSize(B_SIZE_UNLIMITED, 12));
		SetExplicitPreferredSize(BSize(B_SIZE_UNSET, 12));
	}
	void SetLevel(float level)
	{
		if (level > fLevel)
			fLevel = level;
		else
			fLevel = fLevel * 0.6f + level * 0.4f;
		Invalidate();
	}
	void Decay()
	{
		if (fLevel > 0.0005f) {
			fLevel *= 0.8f;
			Invalidate();
		} else if (fLevel != 0.0f) {
			fLevel = 0.0f;
			Invalidate();
		}
	}
	virtual void Draw(BRect)
	{
		BRect r = Bounds();
		SetHighColor(tint_color(ui_color(B_PANEL_BACKGROUND_COLOR), B_DARKEN_1_TINT));
		FillRect(r);
		r.InsetBy(1, 1);
		float db = fLevel > 0.0001f ? 20.0f * log10f(fLevel) : -60.0f;
		float frac = (db + 60.0f) / 60.0f;
		if (frac < 0.0f) frac = 0.0f;
		if (frac > 1.0f) frac = 1.0f;
		const float yellow = r.left + r.Width() * 0.7f;
		const float red = r.left + r.Width() * 0.9f;
		const float end = r.left + r.Width() * frac;
		SetHighColor(40, 170, 60);
		FillRect(BRect(r.left, r.top, end < yellow ? end : yellow, r.bottom));
		if (end > yellow) {
			SetHighColor(220, 190, 40);
			FillRect(BRect(yellow, r.top, end < red ? end : red, r.bottom));
		}
		if (end > red) {
			SetHighColor(210, 50, 40);
			FillRect(BRect(red, r.top, end, r.bottom));
		}
		SetHighColor(tint_color(ui_color(B_PANEL_BACKGROUND_COLOR), B_DARKEN_3_TINT));
		StrokeRect(Bounds());
	}
private:
	float fLevel;
};

// ---------------------------------------------------------------------------------------------

void TrackInputWindow::Open(int track, BWindow *parent)
{
	if (sInstance != NULL) {
		BMessage m(MSG_TI_TRACK);
		m.AddInt32("track", track);
		sInstance->PostMessage(&m);
		sInstance->Activate();
		return;
	}
	sInstance = new TrackInputWindow(track, parent);
	sInstance->Show();
}

// Выбранный сейчас вход карты (Mic in, Line in ...): сохранённый в настройках или тот, что стоит в системе.
BString TrackInputWindow::_CurrentCardInput()
{
	BString pin = Prefs.rec_input_pin;
	if (pin.Length() == 0) {
		std::vector<BString> pins;
		AudioRecorder::ListCardInputs(pins, &pin);
	}
	return pin;
}

BString TrackInputWindow::SourceLabel(int track)
{
	const MixTrack *t = Mix.Track(track);
	if (t == NULL)
		return BString("");
	if (strcmp(t->source, MIX_SOURCE_SYSTEM2) == 0) {
		BString s("2: ");
		s << (Prefs.rec_input_pin2.Length() > 0 ? Prefs.rec_input_pin2.String() : "?");
		return s;
	}
	if (t->source[0] == 0 || strcmp(t->source, MIX_SOURCE_EXTERNAL) == 0) {
		if (Prefs.rec_input_pin.Length() > 0) {
			BString s("1: ");								// первый входной АЦП (у второго подпись «2: ...»)
			s << Prefs.rec_input_pin;
			return s;
		}
		return BString(Language.get("TRK_SRC_SYSTEM"));
	}
	return BString(t->source);
}

TrackInputWindow::TrackInputWindow(int track, BWindow *parent)
	: BWindow(BRect(100, 100, 480, 400), Language.get("TI_TITLE"), B_TITLED_WINDOW,
		B_NOT_ZOOMABLE | B_AUTO_UPDATE_SIZE_LIMITS | B_ASYNCHRONOUS_CONTROLS),
	  fTrack(track), fOutputField(NULL), fMeter(NULL), fTick(NULL)
{
	// --- источник
	fSourceBox = new BBox("box_source");
	fSourceBox->SetLabel(Language.get("TI_SOURCE"));
	fSourceField = new BMenuField("source", NULL, new BPopUpMenu("", true, true));

	fGain = new InGainSlider("gain", Language.get("TI_GAIN"), new BMessage(MSG_TI_GAIN));
	fGain->SetModificationMessage(new BMessage(MSG_TI_GAIN));
	fGain->SetTarget(this);

	fLevel = new InLevelView();
	fTest = new BButton("test", Language.get("TI_TEST"), new BMessage(MSG_TI_TEST));
	fTest->SetTarget(this);

	BGroupLayout *sl = new BGroupLayout(B_VERTICAL, 6);
	fSourceBox->SetLayout(sl);
	sl->SetInsets(10, 15, 10, 10);
	sl->AddView(fSourceField);
	sl->AddView(fGain);
	BGroupView *levelRow = new BGroupView(B_HORIZONTAL, 6);
	levelRow->GroupLayout()->AddView(fLevel, 1.0f);
	levelRow->GroupLayout()->AddView(fTest, 0.0f);
	sl->AddView(levelRow);
	fSourceBox->SetExplicitMinSize(BSize(380, B_SIZE_UNSET));

	// --- монитор
	fMonitorBox = new BBox("box_monitor");
	fMonitorBox->SetLabel(Language.get("TI_MONITOR"));
	fMonitor = new BCheckBox("monitor", Language.get("TI_MON_ON"), new BMessage(MSG_TI_MONITOR));
	fMonitor->SetTarget(this);
	fOutputField = new BMenuField("output", Language.get("TI_MON_OUT"), new BPopUpMenu("", true, true));
	BGroupLayout *ml = new BGroupLayout(B_VERTICAL, 6);
	fMonitorBox->SetLayout(ml);
	ml->SetInsets(10, 15, 10, 10);
	ml->AddView(fMonitor);
	ml->AddView(fOutputField);

	BButton *close = new BButton("close", Language.get("TI_CLOSE"), new BMessage(B_QUIT_REQUESTED));

	BLayoutBuilder::Group<>(this, B_VERTICAL, 10)
		.SetInsets(10)
		.Add(fSourceBox)
		.Add(fMonitorBox)
		.AddGroup(B_HORIZONTAL, 8)
			.AddGlue()
			.Add(close)
		.End();

	if (parent != NULL)
		MoveTo(parent->Frame().left + 80, parent->Frame().top + 100);
	fTick = new BMessageRunner(this, new BMessage(MSG_TI_TICK), 50000);	// спад индикатора и чтение уровня
	_SetTrack(track);
}

TrackInputWindow::~TrackInputWindow()
{
	delete fTick;
	if (fMeter != NULL) {
		fMeter->Stop();
		delete fMeter;
	}
	sInstance = NULL;
}

bool TrackInputWindow::QuitRequested()
{
	_StopTest();
	return true;
}

void TrackInputWindow::_SetTrack(int track)
{
	_StopTest();
	fTrack = track;
	MixTrack *t = Mix.Track(track);
	if (t == NULL)
		return;
	BString title(Language.get("TI_TITLE"));
	title << ": " << t->name;
	SetTitle(title.String());
	fGain->SetValue((int32)floorf(t->recGain * 100.0f + 0.5f));
	_RebuildSources();
	_RebuildOutputs();
	_UpdateEnabled();
}

// Источники: те же пункты, что были в выпадающем списке панели дорожки.
void TrackInputWindow::_RebuildSources()
{
	MixTrack *t = Mix.Track(fTrack);
	if (t == NULL)
		return;
	BMenu *menu = fSourceField->Menu();
	while (menu->CountItems() > 0)
		delete menu->RemoveItem((int32)0);

	std::vector<BString> names;
	AudioRecorder::ListSources(names);

	auto add = [&](const char *label, const char *value, bool marked){
		if (label == NULL) {
			menu->AddSeparatorItem();
			return;
		}
		BMessage *m = new BMessage(MSG_TI_SOURCE);
		m->AddString("value", value);
		BMenuItem *item = new BMenuItem(label, m);
		item->SetTarget(this);
		menu->AddItem(item);
		if (marked)
			item->SetMarked(true);
	};

	const bool legacy = strcmp(t->source, MIX_SOURCE_EXTERNAL) == 0;		// "@external" из старых проектов = системный вход
	const bool systemSrc = (t->source[0] == 0 || legacy);

	std::vector<BString> pins;
	BString cur;
	AudioRecorder::ListCardInputs(pins, &cur);
	if (Prefs.rec_input_pin.Length() > 0)
		cur = Prefs.rec_input_pin;
	bool pinMarked = false;
	for (size_t k = 0; k < pins.size(); k++)
		if (systemSrc && pins[k] == cur)
			pinMarked = true;

	add(Language.get("TRK_SRC_SYSTEM"), "", systemSrc && !pinMarked);
	for (size_t k = 0; k < pins.size(); k++) {
		BString label("1: ");
		label << pins[k];
		BString value("@pin:");
		value << pins[k];
		add(label.String(), value.String(), systemSrc && pins[k] == cur);
	}
	if (!pins.empty()) {
		add(NULL, NULL, false);
		for (size_t k = 0; k < pins.size(); k++) {			// второй входной АЦП карты (вторая дорожка записи)
			BString label("2: ");
			label << pins[k];
			BString value("@pin2:");
			value << pins[k];
			add(label.String(), value.String(), strcmp(t->source, MIX_SOURCE_SYSTEM2) == 0 && pins[k] == Prefs.rec_input_pin2);
		}
	}
	if (!names.empty() || (t->source[0] && !legacy && strcmp(t->source, MIX_SOURCE_SYSTEM2) != 0))
		add(NULL, NULL, false);
	bool found = false;
	for (size_t k = 0; k < names.size(); k++) {
		const bool isCur = (strcmp(t->source, names[k].String()) == 0);
		if (isCur) found = true;
		add(names[k].String(), names[k].String(), isCur);
	}
	if (t->source[0] && !legacy && strcmp(t->source, MIX_SOURCE_SYSTEM2) != 0 && !found)	// узла сейчас нет: показать выбор
		add(t->source, t->source, true);
}

void TrackInputWindow::_RebuildOutputs()
{
	BMenu *menu = fOutputField->Menu();
	while (menu->CountItems() > 0)
		delete menu->RemoveItem((int32)0);
	std::vector<BString> outs;
	HwMonitor::Outputs(outs);
	for (int i = -1; i < (int)outs.size(); i++) {
		const BString name = i < 0 ? BString("") : outs[i];
		BMessage *m = new BMessage(MSG_TI_OUTPUT);
		m->AddString("name", name.String());
		BMenuItem *item = new BMenuItem(i < 0 ? Language.get("TI_MON_ALL") : name.String(), m);
		item->SetTarget(this);
		menu->AddItem(item);
		if (name == Prefs.monitor_output)
			item->SetMarked(true);
	}
	if (menu->FindMarked() == NULL && menu->CountItems() > 0)
		menu->ItemAt(0)->SetMarked(true);
}

void TrackInputWindow::_UpdateEnabled()
{
	const bool recording = Recorder.IsRecording();
	const bool canMonitor = HwMonitor::Available();
	fSourceField->SetEnabled(!recording);
	fGain->SetEnabled(!recording);
	fTest->SetEnabled(!recording);
	fMonitor->SetEnabled(canMonitor);
	fOutputField->SetEnabled(canMonitor);
	fMonitor->SetValue(HwMonitor::IsOn() ? B_CONTROL_ON : B_CONTROL_OFF);
	if (!canMonitor)
		fMonitor->SetLabel(Language.get("TI_MON_NONE"));
	else
		fMonitor->SetLabel(Language.get("TI_MON_ON"));
}

void TrackInputWindow::_StopTest()
{
	if (fMeter != NULL) {
		fMeter->Stop();
		delete fMeter;
		fMeter = NULL;
	}
	if (fTest != NULL)
		fTest->SetLabel(Language.get("TI_TEST"));
	if (fLevel != NULL)
		fLevel->SetLevel(0.0f);
}

// Выбор источника: то же, что делало выпадающее меню панели.
void TrackInputWindow::_ApplySource(const BString &value)
{
	if (value.FindFirst("@pin2:") == 0) {
		BString pin;
		value.CopyInto(pin, 6, value.Length() - 6);
		Prefs.rec_input_pin2 = pin;
		Mix.SetSource(fTrack, MIX_SOURCE_SYSTEM2);
		AudioRecorder::SetCardInput(pin.String(), 1);
	} else if (value.FindFirst("@pin:") == 0) {
		BString pin;
		value.CopyInto(pin, 5, value.Length() - 5);
		Prefs.rec_input_pin = pin;
		Mix.SetSource(fTrack, "");								// вход карты - это системный вход
		AudioRecorder::SetCardInput(pin.String());
	} else {
		Mix.SetSource(fTrack, value.String());
	}
	Pool.changed = true;
	Pool.RedrawWindow();										// подпись кнопки в панели дорожки
}

void TrackInputWindow::MessageReceived(BMessage *msg)
{
	switch (msg->what) {
	case MSG_TI_TRACK: {
		int32 track;
		if (msg->FindInt32("track", &track) == B_OK)
			_SetTrack(track);
		break;
	}
	case MSG_TI_SOURCE: {
		BString value;
		if (msg->FindString("value", &value) == B_OK && Mix.Track(fTrack) != NULL && !Recorder.IsRecording()) {
			_StopTest();
			_ApplySource(value);
			_RebuildSources();
		}
		break;
	}
	case MSG_TI_GAIN: {
		MixTrack *t = Mix.Track(fTrack);
		if (t != NULL) {
			t->recGain = fGain->Value() / 100.0f;
			if (fMeter != NULL)
				fMeter->SetGain(t->recGain);
		}
		break;
	}
	case MSG_TI_TEST:
		if (fMeter != NULL) {
			_StopTest();
		} else if (!Recorder.IsRecording() && Mix.Track(fTrack) != NULL) {
			fMeter = new AudioRecorder();
			fMeter->SetSource(Mix.Track(fTrack)->source);
			fMeter->SetGain(Mix.Track(fTrack)->recGain);
			BString error;
			if (fMeter->StartListening(&error) != B_OK) {
				fprintf(stderr, "BeAE: input test: %s\n", error.String());
				delete fMeter;
				fMeter = NULL;
			} else {
				fTest->SetLabel(Language.get("TI_TEST_STOP"));
			}
		}
		break;
	case MSG_TI_TICK:
		if (fMeter != NULL) {
			float tmp[2048];
			float peak = 0.0f;
			size_t n;
			while ((n = fMeter->ReadListened(tmp, 2048)) > 0) {
				for (size_t i = 0; i < n; i++) {
					const float a = tmp[i] < 0 ? -tmp[i] : tmp[i];
					if (a > peak) peak = a;
				}
			}
			const MixTrack *t = Mix.Track(fTrack);
			fLevel->SetLevel(peak * (t ? t->recGain : 1.0f));
		} else {
			fLevel->Decay();
		}
		if (Recorder.IsRecording() == fTest->IsEnabled())		// запись началась или закончилась
			_UpdateEnabled();
		break;
	case MSG_TI_MONITOR: {
		const bool on = (fMonitor->Value() == B_CONTROL_ON);
		const BString pin = _CurrentCardInput();
		if (HwMonitor::Set(on, pin.String(), Prefs.monitor_output.String()) != B_OK)
			fprintf(stderr, "BeAE: hardware monitoring: no Loopback control found\n");
		fMonitor->SetValue(HwMonitor::IsOn() ? B_CONTROL_ON : B_CONTROL_OFF);
		break;
	}
	case MSG_TI_OUTPUT: {
		BString name;
		if (msg->FindString("name", &name) == B_OK) {
			Prefs.monitor_output = name;
			if (HwMonitor::IsOn()) {				// уже включено: переключить на новый выход
				const BString pin = _CurrentCardInput();
				HwMonitor::Set(true, pin.String(), name.String());
			}
		}
		break;
	}
	default:
		BWindow::MessageReceived(msg);
	}
}
