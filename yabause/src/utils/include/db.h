#ifndef __DB_INCLUDE_H__
#define __DB_INCLUDE_H__

#include "core.h"

#ifdef __cplusplus
extern "C" {
#endif

void DBLookup(int* const cart_type, const char**  cartpath, const char * support_dir);
int DBLookupForceSH2Cache(void);
int DBLookupForceSH2CacheForCode(const char *game_code);
int DBLookupNeedsAccurateSH2TimingForCode(const char *game_code);
int DBLookupLegacySH2FetchTiming(void);
int DBLookupLegacySmpcIntbackTiming(void);
int DBLookupLegacySH2FetchTimingForCode(const char *game_code);
int DBLookupLegacySH2BusTimingForCode(const char *game_code);
int DBLookupLegacySmpcIntbackTimingForCode(const char *game_code);
int DBLookupMpegCard(const char *game_code);
int DBLookupPalPreferredForCode(const char *game_code);


typedef struct GameDB_s{
  const char* game_code;
  const u64 game_id;
  int cart_type;
  const char* filename;
} GameDB;

#ifdef __cplusplus
}
#endif

#endif
