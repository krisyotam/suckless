/* See LICENSE. Unpacked Chromium extensions. */
#ifdef __SAFE_C__
char *__null_terminated _Owned _Nullable extswitch(void);
char *__null_terminated _Owned extcmd(const char *_Nullable args);
#else
char *extswitch(void);
char *extcmd(const char *args);
#endif
