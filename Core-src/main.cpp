/*
   	Copyright (c) 2003, Xentronix
	Author: Frans van Nispen (frans@xentronix.com)
	All rights reserved.
	
	Redistribution and use in source and binary forms, with or without modification,
	are permitted provided that the following conditions are met:
	
	Redistributions of source code must retain the above copyright notice, this list
	of conditions and the following disclaimer. Redistributions in binary form must
	reproduce the above copyright notice, this list of conditions and the following
	disclaimer in the documentation and/or other materials provided with the distribution. 
	
	Neither the name of Xentronix nor the names of its contributors may be used
	to endorse or promote products derived from this software without specific prior
	written permission. 
	
	THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND ANY
	EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES
	OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT
	SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT,
	INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
	PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
	INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT
	LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
	OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
*/

#include <math.h>
#include <AppKit.h>
#include <InterfaceKit.h>
#include <MediaKit.h>
#include <StorageKit.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <View.h>

#include "HwMonitor.h"
#include "ByteSwap.h"
#include "FileImport.h"
#include "Globals.h"
#include "MainWindow.h"
#include "main.h"
#include "OpenPanel.h"
#include "SavePanel.h"
#include "MediaWriter.h"
#include "PeakFile.h"
#include "VMSystem.h"
#include "AudioRecorder.h"
#include "Tracks.h"
#include "Project.h"

extern cookie_record play_cookie;

int main()
{
	MyApplication	*myApp;
	myApp = new MyApplication;
	myApp->Run();
	
	delete (myApp);
	return (0);
}

MyApplication::MyApplication():BApplication("application/x-vnd.BeAE-BeAE")
{
	// Картинки и ресурсы читаются по относительным путям ("./Bitmaps/..."): переходим в папку программы,
	// откуда бы её ни запустили (меню «Приложения», Deskbar, Terminal из другой папки, пакет .hpkg).
	{
		app_info ai;
		if (GetAppInfo(&ai) == B_OK){
			BEntry entry(&ai.ref);
			BPath path;
			if (entry.GetPath(&path) == B_OK && path.GetParent(&path) == B_OK)
				chdir(path.Path());
		}
	}
	BRect rect(50,50,800,600);
	mainWindow = new MainWindow(rect);
	fOpenPanel = new OpenPanel(this);
	fSavePanel = new SavePanel(this);
	Pool.CreateMenu();
	Pool.UpdateToolBar(); // TODO Should be UpdateMenuBar only transformation an analisys
	mainWindow->Show();
}

// Окно уже показано: проверить звуковые карты (для новых предлагается определить задержку записи)
void MyApplication::ReadyToRun()
{
	HwMonitor::Set(false);		// при запуске петля карты везде заглушена (мониторинг включается в окне «Вход дорожки»)
	if (mainWindow != NULL)
		mainWindow->PostMessage(CHECK_CARDS);
}

MyApplication::~MyApplication()
{
	HwMonitor::Restore();		// при выходе петля карты заглушена везде
	Pool.ShutdownPlayer();		// Pool - глобальный объект и умирает позже приложения: без этого вход «BeAE» оставался в системном микшере
	if (fOpenPanel)
		delete fOpenPanel;

	if (fSavePanel)
		delete fSavePanel;
}

bool MyApplication::QuitRequested()
{
	return true;
}

// Сообщение от других программ: «refs» - файлы, которые надо добавить дорожками в открытый проект
static const uint32 MSG_ADD_FILE_TRACK = 'adTr';

void MyApplication::MessageReceived(BMessage *message)
{
	switch (message->what){
	case SAVE_AUDIO:
		if (Pool.save_selection && Pool.selection != NONE){
			save_start = Pool.pointer;		// save selection
			save_end = Pool.r_sel_pointer;
		}else{
			save_start = 0;				// save the whole memory
			save_end = Pool.size;
			Tracks_SaveRange(save_start, save_end);	// без тишины, добавленной лентой времени
		}
		save_whole = !(Pool.save_selection && Pool.selection != NONE);
		Save(message);
		break;
		
	case B_SIMPLE_DATA:
	case B_MIME_DATA:
		if (Pool.size == 0){		// drop on empty is load
			RefsReceived(message);
		}else{
			app_info info;
			GetAppInfo(&info);
			be_roster->Launch(info.signature, message);
		}
		break;

	case MSG_ADD_FILE_TRACK:		// другая программа (SimpleZyn): положить файл на новую дорожку этого проекта
		if (mainWindow){
			BMessage drop(*message);
			drop.what = B_SIMPLE_DATA;		// дальше как при перетаскивании файла в окно
			mainWindow->PostMessage(&drop);
		}
		break;

	case UPDATE_MENU:
		//Pool.UpdateMenu();
		Pool.UpdateToolBar();
		break;

	case DROP_PASTE:
	case B_PASTE:
	case CHANGE_LANGUAGE:
		mainWindow->PostMessage(message);
		break;

	default:
		BApplication::MessageReceived(message);
		break;	
	}
}

void MyApplication::RefsReceived(BMessage *message)
{
	if (Recorder.IsRecording())		// во время записи файлы не открываем
		return;
//	be_app->Lock();

	uint32			ref_num;
	entry_ref		ref;
	BMediaTrack 	*audTrack(NULL);
	media_format	format;
	memset(&format, 0, sizeof(format));
//	media_raw_audio_format *raf(NULL);
//	short			audioFrameSize(1);
//	char			*audioData(NULL);
	int32			frame_size, channels = 1;
	
	Pool.sample_type = NONE;		// for frame moving / resize
	bool temp_pause = play_cookie.pause;;

	ref_num=0;
	if (message->FindRef("refs",ref_num, &ref) == B_OK){

		BMediaFile		inFile(&ref);
		if (inFile.InitCheck() == B_OK){

			mainWindow->SetTitle(Project_Title(ref.name).String());
			be_roster->AddToRecentDocuments(&ref, "application/x-vnd.BeAE-BeAE");	// список «Открыть» - только наши файлы

			Pool.sample_view_dirty = true;	// update the sample-view
			Pool.update_index = true;
			Pool.RedrawWindow();
			play_cookie.pause = true;
			ByteSwap *byteSwap = NULL;
			// gather the necessary format information
			int32 tracks = inFile.CountTracks();
			for (int32 i = 0; i < tracks; i++) {
				BMediaTrack *inTrack = inFile.TrackAt(i);
				inTrack->EncodedFormat(&format);

				if (format.IsAudio()) {
					audTrack = inTrack;
					RequestDecodedFormat(inTrack, format, "open");

//					Pool.m_format = format;
					memcpy(&Pool.m_format, &format, sizeof(Pool.m_format));
					Pool.sample_bits = (format.u.raw_audio.format & 0xf)*8;
					Pool.selection = NONE;
					Pool.frequency = format.u.raw_audio.frame_rate;

//					printf("format : %x\n", format.u.raw_audio.format);

					if (format.u.raw_audio.byte_order != B_MEDIA_HOST_ENDIAN) {
						if (format.u.raw_audio.format == media_raw_audio_format::B_AUDIO_FLOAT
							|| format.u.raw_audio.format == media_raw_audio_format::B_AUDIO_INT
							|| format.u.raw_audio.format == media_raw_audio_format::B_AUDIO_SHORT)
							byteSwap = new ByteSwap(format.u.raw_audio.format);
					}
					Pool.size = audTrack->CountFrames()-1;
					channels = format.u.raw_audio.channel_count;

					Pool.StartProgress(Language.get("LOADING_FILE"), Pool.size);
					
					frame_size = (format.u.raw_audio.format & 0xf)*channels;

#ifndef __VM_SYSTEM	//RAM
					if (Pool.sample_memory)						// create buffer for sample memory, add an extra frame to be able to do
						free(Pool.sample_memory);				//  32bit to 16 bit conversions
					
					Pool.sample_memory = (float*)malloc(Pool.size * channels *4 +1024);
#endif					
				}else{
					inFile.ReleaseAllTracks();
				}
			}

			if (audTrack == NULL || Pool.size <= 0 || channels < 1
				|| format.u.raw_audio.buffer_size == 0 || (format.u.raw_audio.format & 0xf) == 0){
				// нет звуковой дорожки или формат непонятен - не пытаемся читать (раньше цикл мог не завершиться)
				inFile.ReleaseAllTracks();
				Pool.HideProgress();
				Pool.size = 0;
				Pool.sample_type = NONE;
				Pool.selection = NONE;
				play_cookie.pause = temp_pause;
				(new BAlert(NULL,Language.get("LOADING_NO_AUDIO"),Language.get("OK")))->Go();
				Pool.sample_view_dirty = true;
				Pool.update_draw_cache = true;
				Pool.update_index = true;
				Pool.update_peak = true;
				Pool.RedrawWindow();
				Pool.UpdateToolBar();
				return;
			}

			int64 frameCount, framesRead = 0;
			status_t err;
			media_header mh;
			int32 lastPercent, currPercent;
			float completePercent;
			BString status;
			char *buffer = (char*)malloc(format.u.raw_audio.buffer_size);		// temp memory
#ifndef __VM_SYSTEM	//RAM
			float *mem = Pool.sample_memory;									// dest memory
			// read audio from source and write to destination, if necessary
			if (mem) {
#else
			VM.Reset();

			float *convert_buffer = (float*)malloc(format.u.raw_audio.buffer_size*4);		// make sure there can be floats in it
			// read audio from source and write to destination, if necessary
			if (convert_buffer) {
				float *mem = NULL;
#endif			
				frameCount = audTrack->CountFrames();
				int64 i = 0;							// сколько кадров уже прочитано
				int zeroReads = 0;
				const int64 maxFrames = format.u.raw_audio.buffer_size / frame_size;	// сколько кадров помещается в буфер
				lastPercent = -1;
				while (i < frameCount) {
				
					#ifdef __VM_SYSTEM	//RAM
					mem = convert_buffer;
					#endif
					
					// clear buffer first
					memset( buffer, 0, format.u.raw_audio.buffer_size);
					framesRead = 0;
					if ((err = audTrack->ReadFrames(buffer, &framesRead, &mh)) != B_OK) {
						printf("[open] read error: %s\n", strerror(err));
						break;
					}

					if (framesRead <= 0){			// декодер ничего не отдал: два раза подряд - файл закончился раньше, чем обещал заголовок
						if (++zeroReads >= 2){ printf("[open] zero frames, stop at %lld of %lld\n", (long long)i, (long long)frameCount); break; }
						continue;
					}
					zeroReads = 0;
					if (framesRead > maxFrames)		// больше, чем влезает в буфер - защита от порчи памяти
						framesRead = maxFrames;
					if (i + framesRead > frameCount)	// не больше, чем обещано
						framesRead = frameCount - i;

					if(byteSwap != NULL)
						byteSwap->Swap(buffer, format.u.raw_audio.buffer_size);

					switch(format.u.raw_audio.format){
					case media_raw_audio_format::B_AUDIO_FLOAT:	// 0x24  0 == mid, -1.0 == bottom, 1.0 == top (the preferred format for non-game audio)
					{	float *tmp = (float*)buffer;
						float x;
						for (int32 count = 0; count<framesRead*channels; count++){
							x = *tmp++;
							if (x<-1.0)		x = -1.0;
							else if (x>1.0)	x = 1.0;
							*mem++ = x;
						}
					}	break;
					case media_raw_audio_format::B_AUDIO_INT:	// 0x4  0 == mid, 0x80000001 == bottom, 0x7fffffff == top (all >16-bit formats, left-adjusted)
					{	int32 *tmp = (int32*)buffer;
						float x;
						for (int32 count = 0; count<framesRead*channels; count++){
							x = (float)((double)(*tmp++) / 2147483648.0);	// было: целочисленное деление на unsigned, 24/32-битные файлы читались как мусор
							if (x<-1.0)		x = -1.0;
							else if (x>1.0)	x = 1.0;
							*mem++ = x;
						}
					}	break;
					case media_raw_audio_format::B_AUDIO_SHORT:	// 0x2  0 == mid, -32767 == bottom, +32767 == top
					{	int16 *tmp = (int16*)buffer;
						float x;
						for (int32 count = 0; count<framesRead*channels; count++){
							x = *tmp++/32767.0;
							if (x<-1.0)		x = -1.0;
							else if (x>1.0)	x = 1.0;
							*mem++ = x;
						}
					}	break;
					case media_raw_audio_format::B_AUDIO_UCHAR:	// 0x11  128 == mid, 1 == bottom, 255 == top (discouraged but supported format)
					{	uint8 *tmp = (uint8*)buffer;
						float x;
						for (int32 count = 0; count<framesRead*channels; count++){
							x = *tmp++/127.0 -1.0;
							if (x<-1.0)		x = -1.0;
							else if (x>1.0)	x = 1.0;
							*mem++ = x;
						}
					}	break;
					case media_raw_audio_format::B_AUDIO_CHAR:		// 0x1  0 == mid, -127 == bottom, +127 == top (not officially supported format)
					{	int8 *tmp = (int8*)buffer;
						float x;
						for (int32 count = 0; count<framesRead*channels; count++){
							x = *tmp++/127.0;		// xor 128 to invert sign bit
							if (x<-1.0)		x = -1.0;
							else if (x>1.0)	x = 1.0;
							*mem++ = x;
						}
					}	break;
					}
					
					#ifdef __VM_SYSTEM	//RAM
					VM.WriteBlock( convert_buffer, framesRead*channels );
					#endif

					Pool.ProgressUpdate( framesRead );

					i += framesRead;
					completePercent = ((float)i) / ((float)frameCount) * 100;
					currPercent = (int16)floor(completePercent);
					if (currPercent > lastPercent) {
						lastPercent = currPercent;
					}
				}
				inFile.ReleaseAllTracks();
				free(buffer);
				buffer = NULL;
				if (i < Pool.size)					// файл оказался короче заголовка - берём только прочитанное
					Pool.size = i > 0 ? i : 1;
				#ifdef __VM_SYSTEM	//RAM
				free(convert_buffer);
				#endif
			}else{
				Pool.play_mode = NONE;
				Pool.pointer = 0;
				Pool.play_pointer = 0;
				Pool.l_pointer = 0;
				Pool.r_pointer = 0;
				Pool.r_sel_pointer = 0;
				Pool.size = 0;
				Pool.selection = NONE;
				Pool.sample_type = NONE;
				Pool.sample_bits = 16;
				Pool.frequency = 41400.0;

		         (new BAlert(NULL,Language.get("MEM_ERROR"),Language.get("OK")))->Go();

			}
			
			if (channels == 1)
				Pool.sample_type = MONO;
			else
				Pool.sample_type = STEREO;

			Tracks_PlaceActive(0.0);		// файл ложится на ленту времени активной дорожки

			Pool.r_pointer = Pool.size;
			Pool.pointer = 0;
			Pool.r_sel_pointer = Pool.pointer;
			Pool.l_pointer = 0;

#ifndef __VM_SYSTEM	//RAM
			play_cookie.mem = Pool.sample_memory;
			play_cookie.start_mem = Pool.sample_memory;
			play_cookie.end_mem = Pool.sample_memory + Pool.size*Pool.sample_type;
			play_cookie.frequency = Pool.frequency;
			play_cookie.add = 0;
#else			
			play_cookie.mem = 0;
			play_cookie.start_mem = 0;
//			play_cookie.end_mem = Pool.size*Pool.sample_type;
			play_cookie.frequency = Pool.frequency;
			play_cookie.add = 0;
#endif
			Pool.changed = false;
			Pool.HideProgress();

			// create the PeakFile
			Pool.ResetIndexView();
			Hist.Reset();				// reset undo class

			if (IsLaunching() && Prefs.play_when_loaded)
				Pool.mainWindow->PostMessage(TRANSPORT_PLAYS);
			
		}else{
			(new BAlert(NULL,Language.get("LOADING_NO_AUDIO"),Language.get("OK")))->Go();
		}
	}
	
	Pool.sample_view_dirty = true;	// update the sample-view
	Pool.update_draw_cache = true;	// update the draw cache
	Pool.update_index = true;		// update the draw cache
	Pool.update_peak = true;
	Pool.RedrawWindow();
	Pool.InitBufferPlayer( Pool.frequency );

	play_cookie.pause = temp_pause;
	Pool.UpdateToolBar();
	mainWindow->UpdateRecent();
//	be_app->Unlock();
}

//------------------------------------------------------------------ Save

static inline double SaveClip(float v)
{
	return v > 1.0f ? 1.0 : (v < -1.0f ? -1.0 : (double)v);	// перегруз не должен «заворачиваться» через край целого
}

void MyApplication::Save(BMessage *message){
	// Grab the stuff we know is there .. or should be :P

	entry_ref dir_ref, file_ref;
	const char *name;
	BFile newFile;
	BDirectory dir;
	float t;
	
	if ((message->FindRef("directory", &dir_ref) == B_OK)
		&& (message->FindString("name", &name) == B_OK))
	{
		dir.SetTo(&dir_ref);
		if (dir.InitCheck() != B_OK)
			return;

		if (fSavePanel->CompressedSelected()){				// сжатый формат: внешний кодировщик (lame, oggenc, flac, opusenc)
			const int enc = fSavePanel->SelectedEncoder();
			if (enc < 0){
				(new BAlert(NULL, Language.get("ENC_NONE"), Language.get("OK")))->Go();
				return;
			}
			if (Pool.sample_type < 1 || Pool.sample_type > 2 || save_end <= save_start) return;
			SaveWithExternalEncoder(enc, dir_ref, name, Pool.sample_memory + save_start * Pool.sample_type,
				save_end - save_start, Pool.sample_type, Pool.frequency);
			return;
		}

		// расширение по выбранному формату: без него файл не опознают другие программы
		BString fullName(name);
		{
			media_codec_info *c0;
			media_file_format *f0;
			fSavePanel->GetSelectedFormatInfo(&f0, &c0);
			if (f0 != NULL && f0->file_extension[0] != 0){
				BString dot(".");
				dot << f0->file_extension;
				if (fullName.Length() < dot.Length() || fullName.IFindLast(dot.String()) != fullName.Length() - dot.Length())
					fullName << dot;
			}
		}
		name = fullName.String();

		dir.CreateFile(name, &newFile);
		
		BEntry entry(&dir, name);
		if (entry.InitCheck() != B_OK) {
			(new BAlert(NULL, Language.get("CANT_OVERWRITE_FILE"), Language.get("OK")))->Go();
			return;
		}
		entry.GetRef(&file_ref);

		media_codec_info *audioCodec;
		media_file_format *fileFormat;
		media_raw_audio_format *raf(NULL), *raf_in(NULL);
		media_format format;
		memset(&format, 0, sizeof(format));
		char *buffer(NULL);
		bool saveFailed(false);
		int32 frame_size(1);

		fSavePanel->GetSelectedFormatInfo(&fileFormat, &audioCodec);

		if (fileFormat != NULL){						// несжатый: WAV, кодек Raw audio (или без кодека)

//			format = Pool.m_format;
			memcpy(&format, &Pool.m_format, sizeof(format));
			raf_in = &(format.u.raw_audio);
			format.type = B_MEDIA_RAW_AUDIO;

			if (raf_in->format == 1)	raf_in->format = 0x11;
			
			// create media file
			BMediaFile file(&file_ref, fileFormat, B_MEDIA_FILE_REPLACE_MODE);
			if (file.InitCheck() != B_OK){
				(new BAlert(NULL, Language.get("CANT_OVERWRITE_FILE"), Language.get("OK")))->Go();
				return;
			}
			
			BMediaTrack *outTrack = audioCodec ? file.CreateTrack(&format, audioCodec) : file.CreateTrack(&format);

			if (outTrack){
				file.CommitHeader();

				if (save_whole){			// save as
					mainWindow->SetTitle(Project_Title(file_ref.name).String());
				}

				raf = &(format.u.raw_audio);
				int32 channels = raf->channel_count;
				frame_size = (raf->format & 0xf) * raf->channel_count;
				if (frame_size <= 0 || channels <= 0){
					(new BAlert(NULL, Language.get("CODEC_FORMAT_ERROR"), Language.get("OK")))->Go();
					file.CloseFile();
					Pool.save_mode = 0;
					return;
				}
				if (raf->buffer_size < (size_t)frame_size * 64)		// кодек не назвал размер буфера
					raf->buffer_size = frame_size * 2048;
				buffer = (char*)malloc(raf->buffer_size);
				
				int32 buffer_step = raf->buffer_size / frame_size;
#ifndef __VM_SYSTEM	//RAM
				float *mem = Pool.sample_memory + save_start*Pool.sample_type;	// src memory
#else
				float *convert_buffer = (float*)malloc(buffer_step*channels*4);		// make sure there can be floats in it
				// read audio from source and write to destination, if necessary
				if (convert_buffer) {
					VM.ReadBlockAt(save_start, convert_buffer, buffer_step*channels );
					float *mem = convert_buffer;
#endif			

				Pool.StartProgress(Language.get("SAVING_FILE"), save_end-save_start);
				for (int64 i=save_start; i<save_end; i+=buffer_step){

				// fill up the buffer

					int32 block = MIN( (save_end-i) , buffer_step);
					switch(format.u.raw_audio.format){
					case 0x24:	// 0 == mid, -1.0 == bottom, 1.0 == top (the preferred format for non-game audio)
					{	float *tmp = (float*)buffer;
						for (int32 count = 0; count<block*channels; count++){
							*tmp++ = *mem++;
						}
					}	break;
					case 0x4:	// 0 == mid, 0x80000001 == bottom, 0x7fffffff == top (all >16-bit formats, left-adjusted)
					{	int32 *tmp = (int32*)buffer;
						for (int32 count = 0; count<block*channels; count++){
							*tmp++ = (int32)lrint(SaveClip(*mem++) * 2147483647.0);
						}
					}	break;
					case 0x2:	// 0 == mid, -32767 == bottom, +32767 == top
					{	int16 *tmp = (int16*)buffer;
						for (int32 count = 0; count<block*channels; count++){
							*tmp++ = (int16)lrint(SaveClip(*mem++) * 32767.0);
						}
					}	break;
					case 0x11:	// 128 == mid, 1 == bottom, 255 == top (discouraged but supported format)
					{	uint8 *tmp = (uint8*)buffer;
						for (int32 count = 0; count<block*channels; count++){
							*tmp++ = (uint8)(lrint(SaveClip(*mem++) * 127.0) + 128);
						}
					}	break;
					case 0x1:		// 0 == mid, -127 == bottom, +127 == top (not officially supported format)
					{	int8 *tmp = (int8*)buffer;
						for (int32 count = 0; count<block*channels; count++){
							*tmp++ = (int8)lrint(SaveClip(*mem++) * 127.0);
						}
					}	break;
					}

					Pool.ProgressUpdate( block );
					if (outTrack->WriteFrames(buffer, block) != B_OK){
						saveFailed = true;
						break;
					}
					#ifdef __VM_SYSTEM	//RAM
					VM.ReadBlock(convert_buffer, block*channels );
					mem = convert_buffer;
					#endif
				}

				#ifdef __VM_SYSTEM	//RAM
				free(convert_buffer);
				}
				#endif
				
				if (!saveFailed) Pool.changed = false;

				outTrack->Flush();


			}else{
				(new BAlert(NULL, Language.get("CODEC_FORMAT_ERROR"), Language.get("OK")))->Go();
			}

			file.CloseFile();			// только здесь дописывается заголовок (размеры) - тип ставим после

			if (outTrack){
				BNodeInfo ninfo(&newFile);
				if (fileFormat != NULL && fileFormat->mime_type[0] != 0)
					ninfo.SetType(fileFormat->mime_type);
			}
			off_t fsize = 0;
			if (newFile.GetSize(&fsize) == B_OK && fsize == 0)
				entry.Remove();			// пустой файл-«обломок» не оставляем
			if (saveFailed)
				(new BAlert(NULL, Language.get("SAVE_ERROR"), Language.get("OK")))->Go();
			
			free(buffer);
			Pool.HideProgress();
		}else{
			(new BAlert(NULL, Language.get("CODEC_FORMAT_ERROR"), Language.get("OK")))->Go();
			off_t z = 0;
			if (newFile.GetSize(&z) == B_OK && z == 0)
				entry.Remove();
		}
	}else{
		(new BAlert(NULL, Language.get("SAVE_ERROR"), Language.get("OK")))->Go();
	}

	if (Pool.save_mode == 2)
		PostMessage(B_QUIT_REQUESTED);
	if (Pool.save_mode == 1)
		mainWindow->PostMessage(OPEN);

	Pool.save_mode = 0;
}
