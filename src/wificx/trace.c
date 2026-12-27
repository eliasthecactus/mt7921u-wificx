/*
 * SPDX-License-Identifier: BSD-3-Clause
 * The driver's messages. They go to Event Tracing for Windows, so that a user can record them without a
 * kernel debugger (tools/collect-logs.ps1). Debug builds print them to a debugger as well.
 *
 * Never trace keys, passphrases, frame contents or MAC addresses: users publish these logs.
 */

#include "driver.h"

#define MT7921U_TRACE_CHARS 200

/* {0c5442e2-1d37-485a-95e1-79c2adc0fbbd}, also in tools/collect-logs.ps1 */
static const GUID Mt7921uTraceProvider =
    { 0x0c5442e2, 0x1d37, 0x485a, { 0x95, 0xe1, 0x79, 0xc2, 0xad, 0xc0, 0xfb, 0xbd } };

static REGHANDLE g_Mt7921uTraceHandle;

_Use_decl_annotations_
VOID
Mt7921uTraceStart(
    VOID
)
{
    if (!NT_SUCCESS(EtwRegister(&Mt7921uTraceProvider, NULL, NULL, &g_Mt7921uTraceHandle))) {
        g_Mt7921uTraceHandle = 0; /* the driver works without it */
    }
}

_Use_decl_annotations_
VOID
Mt7921uTraceStop(
    VOID
)
{
    if (g_Mt7921uTraceHandle != 0) {
        (void)EtwUnregister(g_Mt7921uTraceHandle);
        g_Mt7921uTraceHandle = 0;
    }
}

/* Any IRQL up to DISPATCH_LEVEL. Only %s for strings: the wide formats need PASSIVE_LEVEL. */
_Use_decl_annotations_
VOID
Mt7921uTrace(
    ULONG Level,
    PCSTR Format,
    ...
)
{
    char text[MT7921U_TRACE_CHARS];
    WCHAR wide[MT7921U_TRACE_CHARS];
    UCHAR etwLevel;
    size_t n = 0;
    va_list args;

    switch (Level) {
    case DPFLTR_ERROR_LEVEL:
        etwLevel = 2;
        break;
    case DPFLTR_WARNING_LEVEL:
        etwLevel = 3;
        break;
    case DPFLTR_INFO_LEVEL:
        etwLevel = 4;
        break;
    default:
        etwLevel = 5;
        break;
    }

#if DBG
    va_start(args, Format);
    (void)vDbgPrintExWithPrefix("mt7921u: ", DPFLTR_IHVNETWORK_ID, Level, Format, args);
    va_end(args);
#endif

    if (g_Mt7921uTraceHandle == 0 || !EtwProviderEnabled(g_Mt7921uTraceHandle, etwLevel, 0)) {
        return;
    }

    va_start(args, Format);
    (void)RtlStringCbVPrintfA(text, sizeof(text), Format, args); /* a message that is too long gets cut */
    va_end(args);
    while (n < MT7921U_TRACE_CHARS - 1 && text[n] != '\0' && text[n] != '\n') {
        wide[n] = (WCHAR)(UCHAR)text[n];
        n++;
    }
    wide[n] = L'\0';
    (void)EtwWriteString(g_Mt7921uTraceHandle, etwLevel, 0, NULL, wide);
}
