/*
 * AudioRecorder - запись звука с аудиовхода Haiku в память BeAE.
 *
 * Формат записи (частота, число каналов, тип отсчётов) выбирает сам микшер/вход:
 * мы подключаемся к первому свободному выходу узла аудиовхода и принимаем то, что он даёт.
 * Данные хранятся как float (моно или стерео) порциями, поэтому длинная запись
 * не перекопируется при росте.
 */
#ifndef AUDIO_RECORDER_H
#define AUDIO_RECORDER_H

#include <MediaDefs.h>
#include <MediaNode.h>
#include <MediaRoster.h>
#include <MediaRecorder.h>
#include <TimeSource.h>
#include <Locker.h>
#include <String.h>
#include <vector>

// Настоящий ли это вход карты (Mic in, Line in ...), а не выходной пин из списка драйвера.
bool AudioRecorderIsCardInputName(const char *name);

class AudioRecorder {
public:
	AudioRecorder();
	~AudioRecorder();

	// Источник записи: "" - системный аудиовход; имя узла Media Kit с свободным звуковым выходом
	// (например, ZynAddSubFX).
	// Действует на следующий Start() (прослушивание для тюнера всегда идёт с системного входа).
	void		SetSource(const char *source) { fSource = source ? source : ""; }
	// Усиление входа (1.0 = без изменений): умножает записанное; действует сразу, в том числе во время записи.
	void		SetGain(float gain) { fGain = gain < 0 ? 0 : gain; }
	// Для источника «Внешний»: создать (on) или убрать узел-приёмник «BeAE recorder» заранее, чтобы его можно было
	// соединить в Cortex до нажатия Record. Во время записи не трогает узел.
	// Имена узлов, к которым можно подключиться (со свободным звуковым выходом), без системного входа и самого BeAE.
	static void	ListSources(std::vector<BString> &names);
	// Звуковые карты (физические входы Media Kit, живые и спящие) без программных узлов; пустая строка в *system -
	// если системного входа нет. Системная карта идёт первой. Имя карты - ключ задержки записи (Prefs.card_latency).
	static void	ListCards(std::vector<BString> &names, BString *system);
	// Карта, с которой идёт или шла последняя запись (имя узла Media Kit; пусто, если неизвестна).
	const char*	CardName() const { return fCardName.String(); }
	// Входы самой звуковой карты (Mic in, Line in ...) из параметра «Input» системного узла. В списке драйвера есть и выходные
	// пины (Line out, Speaker ...): с них идёт шум, поэтому они отброшены. *current - выбранный сейчас вход (пусто, если неизвестен).
	static void	ListCardInputs(std::vector<BString> &names, BString *current);
	// Переключить вход карты по имени (muxIndex - номер параметра «Input» узла, то есть входного АЦП; 0 - с него идёт обычная запись).
	static status_t	SetCardInput(const char *name, int muxIndex = 0);

	// Открыть вход и начать запись. При ошибке вернёт код и текст в *error (ключ языка).
	status_t	Start(BString *error);
	// Остановить запись или прослушивание (данные записи остаются до Clear()).
	void		Stop();
	bool		IsRecording() const { return fRecording; }

	// Прослушивание для тюнера: тот же вход, но звук не сохраняется, а идёт в небольшой кольцевой буфер (моно).
	// Не работает одновременно с записью: Start() останавливает прослушивание, а StartListening() при записи вернёт ошибку.
	status_t	StartListening(BString *error);
	bool		IsListening() const { return fListening; }
	// Новые кадры с прошлого вызова (не больше maxFrames, самые свежие); частота известна после первого буфера.
	size_t		ReadListened(float *dst, size_t maxFrames);
	float		ListenRate() const { return fRate; }

	int64		Frames() const { return fFrames; }
	float		Rate() const { return fRate; }
	int32		Channels() const { return fOutChannels; }	// 1 или 2
	uint32		SourceFormat() const { return fSrcFormat; }	// формат у источника (0x2, 0x4, 0x24 ...)
	int32		SourceChannels() const { return fSrcChannels; }

	// Пики за последний интервал (сбрасываются при чтении).
	void		ReadLevels(float *left, float *right);

	// Скопировать записанное в одну непрерывную область (malloc, +extra float в запасе).
	// Вызывать после Stop(). Вернёт NULL, если данных нет или нет памяти.
	float*		CopyData(size_t extraFloats = 256) const;

	void		Clear();

	// диагностика задержки: метка первого буфера, момент его прихода (system_time), задержка входа
	bigtime_t	FirstStamp() const { return fFirstStamp; }
	bigtime_t	FirstArrival() const { return fFirstArrival; }
	bigtime_t	InputLatency() const { return fInputLatency; }
	// Источник - физический вход (звуковая карта): к нему применяется измеренная задержка железа (Fine tune).
	// У программных источников (другое приложение, «Внешний») её нет.
	bool		IsPhysicalInput() const { return fPhysical; }
	// метка первого буфера, переведённая в system_time (0, если не удалось)
	bigtime_t	FirstStampReal() const { return fFirstStampReal; }
	// Метка первого буфера правдоподобна: близка ко времени его прихода. У узла multi_audio для USB-карты бывает
	// десятки часов разницы (метки и часы BeAE идут по разным источникам времени).
	bool		StampPlausible() const;
	// Момент (system_time), к которому привязано начало записи: метка первого буфера, а если она неправдоподобна -
	// момент прихода первого буфера. Калибровка и запись используют одно и то же правило.
	bigtime_t	AlignReal() const;

	// Огибающая записанного для живого показа: максимум модуля по блокам kPeakBlock кадров.
	enum { kPeakBlock = 256 };
	void		CopyPeaks(std::vector<float> &out);

private:
	bool		_CreateRecorder();
	size_t		_RealSize(const void *data, size_t size);
	static void	_RecordHook(void *cookie, bigtime_t timestamp, void *data, size_t size,
							const media_format &format);
	void		OnBuffer(void *data, size_t size, const media_format &format);
	void		OnListenBuffer(void *data, size_t size, const media_format &format);

	status_t	Open(BString *error, bool listen);

	BString			fSource;
	BString			fCardName;			// имя узла-источника последней открытой записи
	BMediaRecorder	*fRecorder;
	media_node		fInputNode;
	bool			fHaveNode;
	bool			fPhysical;
	volatile bool	fRecording;
	volatile bool	fListening;
	std::vector<float> fRing;			// кольцо прослушивания (моно)
	volatile int64	fRingWritten;		// всего записано кадров в кольцо
	int64			fRingRead;			// сколько уже прочитал тюнер

	std::vector<float*> fChunks;		// блоки по kChunkFloats
	size_t			fChunkUsed;			// занято в последнем блоке (в float)
	volatile int64	fFrames;
	std::vector<float> fPeaks;			// пики по блокам kPeakBlock кадров
	float			fPeakAcc;			// максимум в ещё не закрытом блоке
	int32			fPeakCount;			// кадров в нём
	float			fRate;
	int32			fOutChannels;
	int32			fSrcChannels;
	uint32			fSrcFormat;
	bool			fSwap;
	bool			fFormatKnown;
	int32			fTrimCh;			// multi_audio: реальные данные - первые fTrimCh/fTrimSum буфера (см. AudioRecorder.cpp)
	int32			fTrimSum;
	bool			fTrimOff;			// в хвосте буфера нашлись данные: аддон исправлен, обрезать не нужно
	bool			fOutOfMemory;
	volatile float	fGain;				// усиление входа

	BLocker			fLock;
	volatile float	fPeakL, fPeakR;
	volatile bigtime_t	fFirstStamp, fFirstArrival;
	bigtime_t		fInputLatency;
	volatile bigtime_t	fFirstStampReal;
	BTimeSource		*fTimeSource;
};

extern AudioRecorder Recorder;

#endif
