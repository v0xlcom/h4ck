#pragma once

// The few declarations of libespeak-ng 1.52 that kokoro.cpp uses, so libespeak-ng-dev is not needed.

#ifdef __cplusplus
extern "C" {
#endif

typedef enum { AUDIO_OUTPUT_PLAYBACK, AUDIO_OUTPUT_RETRIEVAL, AUDIO_OUTPUT_SYNCHRONOUS, AUDIO_OUTPUT_SYNCH_PLAYBACK } espeak_AUDIO_OUTPUT;
typedef enum { EE_OK = 0, EE_INTERNAL_ERROR = -1, EE_BUFFER_FULL = 1, EE_NOT_FOUND = 2 } espeak_ERROR;

#define espeakINITIALIZE_PHONEME_IPA 0x0002
#define espeakINITIALIZE_DONT_EXIT 0x8000
#define espeakCHARS_UTF8 1
#define espeakPHONEMES_IPA 0x02

int espeak_Initialize(espeak_AUDIO_OUTPUT output, int buflength, const char* path, int options);
espeak_ERROR espeak_SetVoiceByName(const char* name);
const char* espeak_TextToPhonemes(const void** textptr, int textmode, int phonememode);
espeak_ERROR espeak_Terminate(void);

#ifdef __cplusplus
}
#endif
