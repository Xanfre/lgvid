#include <stdio.h>
#include <stdlib.h>

#ifdef _WIN32
#include <getopt.h>
#define WIN32_MEAN_AND_LEAN
#include <windows.h>
#else
#include <unistd.h>
#endif

#include <SDL3/SDL.h>

#include <lgviddecoder.h>

#ifdef _WIN32
#define LGVID_LIB_NAME "lgvid.dll"
#else
#define LGVID_LIB_NAME "liblgvid.so.1"
#endif

#ifdef DEBUG
#define TRACE_LOG(a,...) SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION, a, __VA_ARGS__)
#else
#define TRACE_LOG(a,...)
#endif

#define IMG_BUFFER_WIDTH  g_lgvidPlayerWidth
#define IMG_BUFFER_HEIGHT g_lgvidPlayerHeight
#define IMG_BUFFER_DEPTH  32
#define IMG_BUFFER_PITCH  (IMG_BUFFER_WIDTH * (IMG_BUFFER_DEPTH / 8))
#define IMG_BUFFER_RMASK  0xFF00
#define IMG_BUFFER_GMASK  0xFF0000
#define IMG_BUFFER_BMASK  0xFF000000
#define MAX_IMG_BUFFERS   8
#define IMG_TEX_PIXFMT    SDL_PIXELFORMAT_BGRA8888

bool g_lgvidSpew         = false;
bool g_lgvidKeepAR       = false;
int g_lgvidPlayerWidth   = 640;
int g_lgvidPlayerHeight  = 480;
char g_lgvidSyncType[16] = "external";

class cLGVideoDecoderHost : public ILGVideoDecoderHost
{
public:
	sFrameFormat m_ff;

	SDL_Renderer *m_pRenderer;
	SDL_Texture *m_pTexture;
	SDL_AudioStream *m_pAudioStream;

	int m_nImgbufCount;
	unsigned char *m_pImgbuf;

protected:
	ILGVideoDecoder2 *m_pDecoder;

	static void SDLCALL audio_callback(void *userdata, SDL_AudioStream *stream, int additional_amount, int total_amount)
	{
		cLGVideoDecoderHost *pHost = (cLGVideoDecoderHost *) userdata;

		if (pHost && pHost->m_pDecoder && additional_amount > 0)
			pHost->m_pDecoder->RequestAudio(additional_amount);
	}

public:
	cLGVideoDecoderHost(SDL_Renderer *pRenderer, SDL_Texture *pTexture)
	{
		m_ff =
		{
			IMG_BUFFER_WIDTH, IMG_BUFFER_HEIGHT, IMG_BUFFER_DEPTH,
			IMG_BUFFER_RMASK, IMG_BUFFER_GMASK, IMG_BUFFER_BMASK,
			FALSE, { 0, 0, 0, 0 }
		};

		m_pRenderer = pRenderer;
		m_pTexture = pTexture;
		m_pAudioStream = NULL;

		m_nImgbufCount = 0;
		m_pImgbuf = new unsigned char[MAX_IMG_BUFFERS * IMG_BUFFER_WIDTH * IMG_BUFFER_HEIGHT];
		memset(m_pImgbuf, 0, MAX_IMG_BUFFERS * IMG_BUFFER_WIDTH * IMG_BUFFER_HEIGHT);

		m_pDecoder = NULL;
	}

	~cLGVideoDecoderHost()
	{
		OnEnd();

		delete[] m_pImgbuf;
	}

	STDMETHOD_(BOOL,GetConfigValue)(const char *name, char *buffer, int len)
	{
		TRACE_LOG("GetConfigValue(%s,%p,%d)\n", name ? name : "", buffer, len);

		if (!name || !*name)
			return FALSE;

		if ((g_lgvidSpew && !strcmp(name, "ffmpeg_spew"))
			|| (g_lgvidKeepAR && !strcmp(name, "movie_keep_aspect_ratio")))
			return TRUE;

		if (*g_lgvidSyncType && !strcmp(name, "movie_sync_type"))
		{
			if (buffer && len > 0)
			{
				if (len > 1)
					strncpy(buffer, g_lgvidSyncType, len - 1);
				buffer[len - 1] = '\0';
			}

			return TRUE;
		}

		return FALSE;
	}

	STDMETHOD_(void,LogPrint)(const char *s)
	{
		SDL_Log("lgvid: %s\n", s);
	}


	STDMETHOD_(void*,FileOpen)(const char *filename)
	{
		TRACE_LOG("FileOpen(%s)\n", filename ? filename : "");

		if (!filename || !*filename)
			return NULL;

		FILE *f = fopen(filename, "rb");
		return f;
	}

	STDMETHOD_(void,FileClose)(void *handle)
	{
		TRACE_LOG("FileClose(%p)\n", handle);

		fclose((FILE*)handle);
	}

	STDMETHOD_(size_t,FileSize)(void *handle)
	{
		TRACE_LOG("FileSize(%p)\n", handle);

		FILE *f = (FILE*)handle;

		size_t pos = ftell(f);
		fseek(f, 0, SEEK_END);
		size_t size = ftell(f);
		fseek(f, pos, SEEK_SET);

		return size;
	}

	STDMETHOD_(size_t,FileRead)(void *handle, void *buf, size_t count)
	{
		TRACE_LOG("FileRead(%p,%p,%zu)\n", handle, buf, count);

		return fread(buf, 1, count, (FILE*)handle);
	}

#ifdef _WIN32
	STDMETHOD_(size_t,FileSeek)(void *handle, long offset, int origin)
#else
	STDMETHOD_(size_t,FileSeek)(void *handle, int offset, int origin)
#endif
	{
		TRACE_LOG("FileSeek(%p,%d,%d)\n", handle, offset, origin);

		return fseek((FILE*)handle, offset, origin);
	}


	STDMETHOD_(BOOL,CreateAudioBuffer)(int nSampleRate, int nChannels, int nBufferSize)
	{
		return CreateAudioBuffer2(nSampleRate, nChannels, 16, nBufferSize);
	}

	STDMETHOD_(BOOL,CreateAudioBuffer2)(int nSampleRate, int nChannels, int nBitsPerSample, int nBufferSize)
	{
		TRACE_LOG("CreateAudioBuffer2(%d,%d,%d,%d)\n", nSampleRate, nChannels, nBitsPerSample, nBufferSize);

		if (nBitsPerSample < 8 || nBitsPerSample > 32 || nBitsPerSample % 8 != 0)
			return FALSE;

		SDL_AudioFormat audioFmt;
		switch (nBitsPerSample)
		{
			case 8:
				audioFmt = SDL_AUDIO_U8;
				break;
			case 16:
			default:
				audioFmt = SDL_AUDIO_S16;
				break;
			case 32:
				audioFmt = SDL_AUDIO_S32;
				break;
		}

		SDL_AudioSpec audioSpec =
		{
			audioFmt,
			nChannels,
			nSampleRate
		};

		if (m_pAudioStream)
			SDL_DestroyAudioStream(m_pAudioStream);
		m_pAudioStream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &audioSpec, audio_callback, (void *) this);

		return m_pAudioStream != NULL;
	}

	STDMETHOD_(int,QueueAudioData)(void *data, int len)
	{
		TRACE_LOG("QueueAudioData(%p,%d)\n", data, len);

		if (!m_pAudioStream)
			return len;

		int test = SDL_PutAudioStreamData(m_pAudioStream, data, len) ? len : 0;
		return test ? len : 0;
	}


	STDMETHOD_(void,GetFrameFormat)(sFrameFormat &fmt)
	{
		TRACE_LOG("GetFrameFormat(fmt)\n");

		fmt = m_ff;
	}

	STDMETHOD_(void*,CreateImageBuffer)()
	{
		TRACE_LOG("CreateImageBuffer()\n");

		if (m_nImgbufCount >= MAX_IMG_BUFFERS)
			return NULL;

		return (void*)&m_pImgbuf[m_nImgbufCount++ * IMG_BUFFER_WIDTH * IMG_BUFFER_HEIGHT];
	}

	STDMETHOD_(BOOL,LockBuffer)(void *handle, sLockResult &lock)
	{
		TRACE_LOG("LockBuffer(%p,lock)\n", handle);

		lock.buffer = (char *) m_pImgbuf;
		lock.pitch = IMG_BUFFER_PITCH;

		return TRUE;
	}

	STDMETHOD_(void,UnlockBuffer)(void *handle)
	{
		TRACE_LOG("UnlockBuffer(%p)\n", handle);
	}

	STDMETHOD_(void,BeginVideoFrame)(void *handle)
	{
		TRACE_LOG("BeginVideoFrame(%p)\n", handle);

		if (m_pTexture)
			SDL_UpdateTexture(m_pTexture, NULL, m_pImgbuf, IMG_BUFFER_PITCH);
	}

	STDMETHOD_(void,EndVideoFrame)()
	{
		TRACE_LOG("BeginVideoFrame()\n");

		if (m_pRenderer && m_pTexture)
		{
			SDL_RenderClear(m_pRenderer);
			SDL_RenderTexture(m_pRenderer, m_pTexture, NULL, NULL);
			SDL_RenderPresent(m_pRenderer);
		}
	}

	//

	STDMETHOD_(void,OnStart)(ILGVideoDecoder2 *pDecoder)
	{
		TRACE_LOG("OnStart()\n");

		m_pDecoder = pDecoder;
		if (m_pAudioStream)
			SDL_ResumeAudioStreamDevice(m_pAudioStream);
	}

	STDMETHOD_(void,OnEnd)()
	{
		TRACE_LOG("OnEnd()\n");

		if (m_pAudioStream)
		{
			SDL_DestroyAudioStream(m_pAudioStream);
			m_pAudioStream = NULL;
		}
		m_pDecoder = NULL;
	}
};

static ILGVideoDecoder2 *DummyCreateLGVideoDecoder2(ILGVideoDecoderHost *pHostIface, const char *filename)
{
	return NULL;
}

static void usage(const char *argv0)
{
#ifdef _WIN32
	SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, "Usage", "lgvidplay [-v] [-a] [-s sync_type] [-w width] [-h height] filename", NULL);
#else
	fprintf(stderr, "Usage:\n\t%s [-v] [-a] [-s sync_type] [-w width] [-h height] filename\n", argv0);
#endif
}

int main(int argc, char **argv)
{
	int ret = -1;

	int opt;
	while ((opt = getopt(argc, argv, "vas:w:h:")) != -1)
	{
		switch (opt)
		{
			case 'v':
				g_lgvidSpew = true;
				break;
			case 'a':
				g_lgvidKeepAR = true;
				break;
			case 'w':
				g_lgvidPlayerWidth = atoi(optarg);
				if (g_lgvidPlayerWidth < 640)
					g_lgvidPlayerWidth = 640;
				break;
			case 'h':
				g_lgvidPlayerHeight = atoi(optarg);
				if (g_lgvidPlayerHeight < 480)
					g_lgvidPlayerHeight = 480;
				break;
			case 's':
				strncpy(g_lgvidSyncType, optarg, sizeof(g_lgvidSyncType) - 1);
				break;
			default:
				usage(argv[0]);
				return ret;
		}
	}

	if (optind >= argc)
	{
		usage(argv[0]);
		return ret;
	}

	SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO);

	SDL_SharedObject *pLGVid = SDL_LoadObject(LGVID_LIB_NAME);
	if (pLGVid)
	{
		PCREATELGVIDEODECODER2 CreateLGVideoDecoder2 = (PCREATELGVIDEODECODER2)SDL_LoadFunction(pLGVid, "CreateLGVideoDecoder2");
		if (!(void *) CreateLGVideoDecoder2)
			CreateLGVideoDecoder2 = DummyCreateLGVideoDecoder2;

		SDL_Window *pWindow = NULL;
		SDL_Renderer *pRenderer = NULL;
		if (SDL_CreateWindowAndRenderer("LGVid Player", IMG_BUFFER_WIDTH, IMG_BUFFER_HEIGHT, SDL_WINDOW_RESIZABLE, &pWindow, &pRenderer))
		{
			SDL_SetRenderLogicalPresentation(pRenderer, IMG_BUFFER_WIDTH, IMG_BUFFER_HEIGHT, SDL_LOGICAL_PRESENTATION_LETTERBOX);

			SDL_Texture *pTexture = SDL_CreateTexture(pRenderer, IMG_TEX_PIXFMT, SDL_TEXTUREACCESS_STREAMING, IMG_BUFFER_WIDTH, IMG_BUFFER_HEIGHT);
			if (pTexture)
			{
				cLGVideoDecoderHost host(pRenderer, pTexture);

				ILGVideoDecoder2 *pDecoder = CreateLGVideoDecoder2(&host, argv[optind]);
				if (pDecoder && pDecoder->Start())
				{
					host.OnStart(pDecoder);

					const Uint64 starttime = SDL_GetTicks();
					Uint64 lastupdate = starttime;
					while (!pDecoder->IsFinished())
					{
						bool display = false;

#ifdef _WIN32
						Sleep(5);
#else
						usleep(5000);
#endif

						const Uint64 frametime = SDL_GetTicks();
						const Uint64 ms_since_last_update = (frametime - lastupdate);

						if ( pDecoder->IsVideoFrameAvailable() )
						{
							// display frame
							display = true;
						}
						else
						{
							// no video availble or ready, run updates at ~10 fps (for sound mixer and message pumping)
							if (ms_since_last_update < 100)
								continue;
						}

						lastupdate = frametime;

						if (display)
						{
							// video refresh event received
							pDecoder->RequestVideoFrame();

							/*if ( pDecoder->IsFinished() )
								break;*/
						}

						SDL_PumpEvents();

						if (SDL_PeepEvents(NULL, 0, SDL_PEEKEVENT, SDL_EVENT_QUIT, SDL_EVENT_QUIT) > 0)
							break;

						const bool *keystate = SDL_GetKeyboardState(NULL);
						if (keystate[SDL_SCANCODE_Q] || keystate[SDL_SCANCODE_ESCAPE])
							break;
					}

					ret = 0;

					host.OnEnd();
				}
				else
					SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Failed to create decoder.\n");

				if (pDecoder)
					pDecoder->Destroy();

				SDL_DestroyTexture(pTexture);
			}
			else
				SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Failed to create SDL texture.\n");
		}
		else
			SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Failed to create SDL window and renderer.\n");

		SDL_DestroyRenderer(pRenderer);
		SDL_DestroyWindow(pWindow);
	}
	else
		SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Failed to load " LGVID_LIB_NAME ".\n");

	SDL_UnloadObject(pLGVid);

	SDL_Quit();

	return ret;
}
