/*
 * Mixer.h - многодорожечный микшер с клипами (без зависимостей от Haiku, чтобы тестировать на Linux).
 *
 * Звук хранится в неизменяемых источниках (MixSource), на которые ссылаются клипы (MixClip):
 * «источник, с какого кадра, сколько кадров, где лежит на шкале времени». Один источник может
 * лежать в нескольких клипах (копии) - память не дублируется. Дорожка = параметры канала
 * (громкость, баланс, mute, solo, эффекты) + список клипов.
 *
 * Одна дорожка активна, и один её клип («активный клип») лежит не в микшере, а в Pool.sample_memory
 * (правка, фильтры, undo): буфер Pool покрывает всю ленту времени, поэтому номер кадра в нём и есть
 * время. Остальные клипы этой дорожки и все клипы других дорожек микшер воспроизводит сам.
 * Переключение между клипами - см. Tracks.cpp.
 */
#ifndef MIXER_H
#define MIXER_H

#include <stdint.h>
#include "Envelope.h"
#include <stddef.h>
#include <stdlib.h>
#include <atomic>
#include <memory>
#include <vector>
#include "FxChain.h"
#include "Metronome.h"

#define MIX_MAX_TRACKS	64		// не жёсткий предел: при необходимости можно увеличить (см. TODO.md)
#define MIX_MASTER		MIX_MAX_TRACKS		// номер мастер-шины для Fx(): не дорожка, удалить нельзя

// Неизменяемый кусок звука (interleaved float, 1 или 2 канала).
struct MixSource {
	float	*data;
	int64_t	frames;
	int		channels;
	float	rate;
	MixSource() : data(NULL), frames(0), channels(2), rate(44100.0f) {}
	~MixSource() { free(data); }
private:
	MixSource(const MixSource &);
	MixSource &operator=(const MixSource &);
};
typedef std::shared_ptr<const MixSource> SourceRef;

// Источник из копии данных (nullptr, если нет памяти или аргументы неверны).
SourceRef MakeSource(const float *data, int64_t frames, int channels, float rate);

struct MixClip {
	SourceRef	src;
	int64_t		start;		// первый кадр в источнике
	int64_t		len;		// число кадров
	double		pos;		// начало на ленте времени, секунды (>= 0)
	bool		locked;		// закреплён во времени: сдвигать нельзя
	bool		selected;	// входит в выделение нескольких клипов (активный клип выделен всегда)
	int			group;		// номер группы (0 - клип не в группе); клипы группы выделяются и двигаются как один
	MixClip() : start(0), len(0), pos(0), locked(false), selected(false), group(0) {}
	float	Rate() const { return src ? src->rate : 44100.0f; }
	double	Length() const { return src ? (double)len / src->rate : 0.0; }	// секунды
	double	End() const { return pos + Length(); }
};

// Перекрытие клипов одной дорожки при включённом кроссфейде: когда следующий клип начинается внутри
// предыдущего и заканчивается позже него, предыдущий затухает, а следующий нарастает на участке
// от начала следующего до конца предыдущего. Вложенные клипы (целиком внутри другого) просто микшируются.
struct ClipSpan { double start, end; };
struct ClipFade {
	double inEnd;		// нарастание от начала клипа до этого времени (<= начала клипа - нет)
	double outStart;	// затухание от этого времени до конца клипа (>= конца клипа - нет)
};
// Время начала/конца k-го клипа дорожки; номер clips.size() - дополнительный отрезок extra (активный клип в Pool), если haveExtra.
ClipFade ComputeClipFade(const std::vector<struct MixClip> &clips, bool haveExtra, const ClipSpan &extra, size_t i);
float	ClipFadeGain(const ClipSpan &s, const ClipFade &f, double t);	// множитель 0..1 в момент t (равномощный)

#define MIX_SOURCE_SYSTEM2	"@system2"	// системный вход, второй выход узла карты (второй АЦП); эксперимент
#define MIX_SOURCE_EXTERNAL	"@external"	// УСТАРЕЛО (режим «Внешний» убран): встречается в старых проектах, читается как системный вход

struct MixTrack {
	bool	used;
	int		channels;		// формат по умолчанию для пустой дорожки (1 или 2)
	float	rate;
	float	gain;			// 0..2 (линейно)
	float	pan;			// -1 (лево) .. +1 (право)
	bool	mute, solo, armed;
	bool	grid;			// у дорожки включена липкая сетка
	bool	sticky;			// «липкие»: края клипов притягиваются друг к другу при перетаскивании (но можно наплыть)
	bool	xfade;			// перекрывающиеся клипы: false - микшируются, true - кроссфейд
	bool	autoOpen;			// полоса автоматизации развёрнута (иначе тонкая)
	bool	showVol, showPan;	// показывать в полосе автоматизации кривые громкости/панорамы (на звук не влияет)
	char	name[64];
	float	recGain;		// усиление входа при записи (1.0 = 100 %, 0..1.5); в проект не сохраняется
	char	source[96];		// источник записи: пусто - системный вход; иначе имя узла Media Kit
	std::vector<MixClip>	clips;
	Envelope	volEnv;			// автоматизация громкости (дБ, множитель поверх gain); пусто - выключена
	Envelope	panEnv;			// автоматизация панорамы (прибавляется к pan); пусто - выключена
	MixTrack() { Reset(); }
	void	Reset()
	{
		used = false; channels = 2; rate = 44100.0f; gain = 1.0f; recGain = 1.0f; pan = 0;
		mute = solo = armed = grid = xfade = sticky = autoOpen = showVol = showPan = false; name[0] = 0; source[0] = 0; clips.clear(); volEnv.Clear(); panEnv.Clear();
	}
};

class Mixer {
public:
	Mixer();
	~Mixer();

	int		TrackCount() const { return fCount; }
	const MixTrack *Track(int i) const { return (i>=0 && i<MIX_MAX_TRACKS && fTracks[i].used) ? &fTracks[i] : NULL; }
	MixTrack *Track(int i)		{ return (i>=0 && i<MIX_MAX_TRACKS && fTracks[i].used) ? &fTracks[i] : NULL; }

	// Дорожки. AddTrack: данные копируются, получается дорожка с одним клипом на 0 с (если frames > 0).
	int		AddTrack(const char *name, const float *data, int64_t frames, int channels, float rate = 44100.0f);
	int		AddEmptyTrack(const char *name, int channels);
	int		DuplicateTrack(int i, const char *nameSuffix);	// дубль дорожки как есть (клипы, громкость, эффекты, автоматизация); индекс или -1
	void	RemoveTrack(int i);								// основную (0) удалить нельзя
	void	ResetAll();										// новый проект: одна пустая дорожка 0
	int		Active() const { return fActive; }
	void	SetActive(int i) { if (Track(i)) fActive = i; }
	int		ArmedTrack() const;							// -1, если нет

	// Клипы дорожки (правит только поток интерфейса; воспроизведение читает под замком).
	int		ClipCount(int lane) const { return (lane>=0 && lane<MIX_MAX_TRACKS && fTracks[lane].used) ? (int)fTracks[lane].clips.size() : 0; }
	const MixClip *Clip(int lane, int idx) const;
	int		AddClip(int lane, const SourceRef &src, int64_t start, int64_t len, double pos);	// индекс или -1
	bool	RemoveClip(int lane, int idx);
	bool	TakeClip(int lane, int idx, MixClip &out);	// убрать и вернуть (клип уходит в Pool)
	bool	SetClipPos(int lane, int idx, double pos);
	bool	SetClipLocked(int lane, int idx, bool locked);
	bool	SetClipSelected(int lane, int idx, bool selected);
	bool	SetClipGroup(int lane, int idx, int group);
	bool	SetClipRange(int lane, int idx, int64_t start, int64_t len);
	void	ClearClips(int lane);
	int		LaneChannels(int lane) const;				// 1, если все клипы моно, иначе 2
	int		ClipAt(int lane, double time) const;		// клип, накрывающий время (последний из подходящих), или -1

	void	SetGain(int i, float g);
	void	SetPan(int i, float p);
	void	SetMute(int i, bool m);
	void	SetSolo(int i, bool s);
	void	SetSource(int i, const char *source);			// источник записи дорожки (см. MixTrack::source)
	void	SetGrid(int i, bool g);
	void	SetCrossfade(int i, bool x);
	void	SetSticky(int i, bool s);
	void	SetAutoOpen(int i, bool open);
	void	SetShowAuto(int i, bool vol, bool pan);		// какие кривые автоматизации показывать под дорожкой
	// Притяжка к краям соседних клипов дорожки: начало клипа - к концу соседа, конец клипа - к началу соседа,
	// если до края не дальше tol секунд; дальше клип свободно наплывает. skipClip - номер двигаемого клипа в
	// микшере (-1 - нет), skipSelected - не считать соседями выделенные (они едут вместе с клипом).
	double	StickPos(int lane, double pos, double len, double tol, int skipClip = -1, bool skipSelected = false) const;
	// Отрезок на ленте (сек), который занимает активный клип в Pool; нужен кроссфейду. start >= end - нет клипа.
	void	SetActiveSpan(double start, double end) { fActiveStart = start; fActiveEnd = end; }

	// Темп проекта и сетка. Проект к тактам не привязан: темп нужен только для шага сетки.
	// Глубина: 1 = целая нота (4 удара), 2, 4 (= удар), 8, 16, 32.
	double	Bpm() const { return fBpm; }
	void	SetBpm(double bpm);
	int		GridDiv() const { return fGridDiv; }
	void	SetGridDiv(int div);						// длительность ноты сетки: 1, 2, 4, 8, 16, 32
	int		Meter() const { return fMeter; }
	void	SetMeter(int meter);						// музыкальный размер: Metronome::M44 .. M24 (метроном и линии тактов в сетке)
	double	GridStep() const { return 60.0 / fBpm / 8.0 * Metronome::StepUnits(fGridDiv); }	// секунд между линиями
	double	BarLength() const { return 60.0 / fBpm / 8.0 * Metronome::BarUnits(fMeter); }
	double	Snap(int lane, double t) const;

	// Метроном-барабанщик: звучит при воспроизведении, в Mixdown не попадает
	void	SetMetronome(bool on) { fMetroOn = on; }
	bool	MetronomeOn() const { return fMetroOn; }
	void	SetMetroVolume(float v) { fMetroVol = v < 0 ? 0 : (v > 1 ? 1 : v); fRevision++; }
	float	MetroVolume() const { return fMetroVol; }			// t притянуто к сетке, если у дорожки она включена

	void	SetArmed(int i, bool a, bool exclusive = true);	// exclusive: R включается только у этой дорожки; иначе добавляется к уже включённым
	int		ArmedTracks(int *out, int max) const;		// номера дорожек с включённым R, по возрастанию; возвращает их число
	FxChain	&Fx(int i) { return fFx[i == MIX_MASTER ? MIX_MASTER : ((i>=0 && i<MIX_MAX_TRACKS) ? i : 0)]; }	// цепочка эффектов дорожки (MIX_MASTER - мастер-шины)

	// Мастер-шина: последняя в цепи, после сложения всех дорожек. Громкость, mute и цепочка эффектов (Fx(MIX_MASTER)).
	// Метроном идёт мимо мастера (это подсказка для слуха, в Mixdown его нет).
	float	MasterGain() const { return fMasterGain; }
	bool	MasterMute() const { return fMasterMute; }
	void	SetMasterGain(float g) { fMasterGain = g<0?0:(g>2?2:g); fRevision++; }
	void	SetMasterMute(bool m) { fMasterMute = m; fRevision++; }
	bool	MasterAutoOpen() const { return fMasterAutoOpen; }			// развёрнута ли полоса автоматизации мастера
	void	SetMasterAutoOpen(bool o) { fMasterAutoOpen = o; fRevision++; }
	// Автоматизация: чтение и замена огибающих целиком (под замком микшера, можно из интерфейса).
	void	GetEnvelopes(int i, Envelope &vol, Envelope &pan);
	void	SetEnvelopes(int i, const Envelope &vol, const Envelope &pan);
	double	PlayNow() const { return fPlayNow; }
	void	GetMasterEnvelope(Envelope &vol);
	void	SetMasterEnvelope(const Envelope &vol);

	float	MasterPeakL() const { return fMasterPeakL; }
	float	MasterPeakR() const { return fMasterPeakR; }

	// Конец самого дальнего клипа, лежащего в микшере (сек); 0, если клипов нет
	double	EndTimeExtras() const;
	// Счётчик изменений параметров - интерфейс перерисовывается, когда он меняется
	int		Revision() const { return fRevision.load(); }
	void	Touch() { fRevision++; }

	// Задержка записи (кадров): записанные данные сдвигаются на это число кадров назад.
	void	SetRecordOffset(int64_t frames) { fRecordOffset = frames; }
	int64_t	RecordOffset() const { return fRecordOffset; }

	// Вызывается из аудио-callback. buf - уже заполненный активным клипом стерео-буфер
	// (interleaved L,R), frames - число кадров. activePos - позиция в буфере Pool (в его кадрах,
	// он же время на ленте) на начало буфера, activeRate - частота Pool (отрицательная = реверс),
	// sysRate - частота выхода. Подмешивает остальные клипы, применяет эффекты и канал дорожки.
	void	Process(float *buf, int frames, double activePos, double activeRate,
				double sysRate, bool mixExtras);

	// Пиковые уровни последнего буфера для дорожки (для индикаторов)
	float	PeakL(int i) const { return (i>=0 && i<MIX_MAX_TRACKS) ? fPeakL[i] : 0; }
	float	PeakR(int i) const { return (i>=0 && i<MIX_MAX_TRACKS) ? fPeakR[i] : 0; }

private:
	void	Lock();
	void	Unlock();
	bool	TryLock();
	void	ApplyMaster(float *buf, int frames, double sysRate, double now, double tstep, bool useEnv);
	static void Gains(const MixTrack &t, bool anySolo, float &gl, float &gr);

	MixTrack	fTracks[MIX_MAX_TRACKS];
	FxChain		fFx[MIX_MAX_TRACKS + 1];		// последняя - мастер
	float		fTmp[2 * 4096];			// буфер одной дорожки при обработке эффектами
	int			fCount;
	int64_t		fRecordOffset;
	std::atomic_flag fLock;
	float		fPeakL[MIX_MAX_TRACKS], fPeakR[MIX_MAX_TRACKS];
	float		fMasterGain;
	Envelope	fMasterVol;
	volatile double	fPlayNow;		// время на ленте начала последнего обработанного блока, сек
	bool		fMasterMute;
	bool		fMasterAutoOpen;
	float		fMasterPeakL, fMasterPeakR;
	int			fActive;
	volatile double	fActiveStart, fActiveEnd;
	std::atomic<int> fRevision;
	double		fBpm;
	int			fGridDiv;
	int			fMeter;
	float		fMetroVol;			// 0..1, по умолчанию 0.7
	std::atomic<bool> fMetroOn;
	Metronome	fMetro;
	double		fNextNow;				// ожидаемое время на ленте для следующего буфера (поиск перемотки)
	bool		fHaveNext;
};

// Клипы дорожки (копия списка) в стерео-буфер dst (n кадров): для построения огибающей ключа (KeyCache.cpp)
void Mixer_RenderClips(const std::vector<MixClip> &clips, bool xfade, float *dst, int n, double t0, double tstep);

extern Mixer Mix;
#endif
