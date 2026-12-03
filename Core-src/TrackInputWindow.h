/*
 * TrackInputWindow - окно «Вход дорожки» (по образцу окна «Аудио параметры» в Haiku Softphone).
 * Кнопка с названием источника в панели дорожки открывает его. В окне:
 *  - «Источник»: выбор входа (системный вход, входы карты, узлы Media Kit), усиление 0..150 %,
 *    индикатор уровня и кнопка «Тест»;
 *  - «Монитор»: аппаратный мониторинг (петля карты, см. HwMonitor) и выбор выхода для него.
 * Не компилировалось и не проверялось на Haiku.
 */
#ifndef TRACK_INPUT_WINDOW_H
#define TRACK_INPUT_WINDOW_H

#include <Window.h>
#include <String.h>

class AudioRecorder;
class BButton;
class BCheckBox;
class BMenuField;
class BMessageRunner;
class BPopUpMenu;
class BSlider;
class BBox;
class InLevelView;

class TrackInputWindow : public BWindow {
public:
	// Открыть окно для дорожки (если уже открыто - показать для этой дорожки).
	static void		Open(int track, BWindow *parent);
	// Подпись источника для кнопки в панели дорожки.
	static BString	SourceLabel(int track);

	virtual void	MessageReceived(BMessage *msg);
	virtual bool	QuitRequested();

private:
					TrackInputWindow(int track, BWindow *parent);
	virtual			~TrackInputWindow();

	void			_SetTrack(int track);
	void			_RebuildSources();
	void			_RebuildOutputs();
	void			_UpdateEnabled();
	void			_StopTest();
	void			_ApplySource(const BString &value);
	static BString	_CurrentCardInput();

	int				fTrack;
	BBox			*fSourceBox, *fMonitorBox;
	BMenuField		*fSourceField, *fOutputField;
	BSlider			*fGain;
	InLevelView		*fLevel;
	BButton			*fTest;
	BCheckBox		*fMonitor;
	AudioRecorder	*fMeter;			// слушает вход, пока идёт проверка
	BMessageRunner	*fTick;
};

#endif
