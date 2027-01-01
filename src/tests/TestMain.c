// Test runner. One translation unit: the code under test and the test files are
// included below, so a test can reach static functions.
//
// Usage: rclone-app-tests.exe [filter]
// Runs the tests whose name contains filter (all by default). Exits with 1 when a
// test fails or no test matches the filter.

#include "Base.h"
#include "Platform.h"
#include "tests/Test.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include <windows.h>

// NOTE: Copies of the Win32Platform.c page functions, which Memory.c calls; the tests leave that file out.
static uptr g_TestFailingPageReserveCall;
static b32 g_TestShouldFailPageCommit;
static uptr g_TestPageReserveCallCount;
static void* g_TestLastPageReserve;

void* sysReservePages(uptr size)
{
    g_TestPageReserveCallCount += 1;
    if (g_TestPageReserveCallCount == g_TestFailingPageReserveCall)
    {
        return 0;
    }
    g_TestLastPageReserve = VirtualAlloc(0, size, MEM_RESERVE, PAGE_NOACCESS);
    return g_TestLastPageReserve;
}

b32 sysCommitPages(void* memory, uptr size)
{
    return !g_TestShouldFailPageCommit && VirtualAlloc(memory, size, MEM_COMMIT, PAGE_READWRITE) != 0;
}

void sysDecommitPages(void* memory, uptr size)
{
    VirtualFree(memory, size, MEM_DECOMMIT);
}

void sysFreePages(void* memory)
{
    VirtualFree(memory, 0, MEM_RELEASE);
}

static f64 g_TestSeconds;

f64 sysGetSeconds(void)
{
    return g_TestSeconds;
}

// NOTE: Image.c writes PNGs with it; no test does.
b32 sysWriteFile(MemoryStack* scratch, Str8 path, Str8 data)
{
    (void)scratch;
    (void)path;
    (void)data;
    return 0;
}

// Code under test.
#include "Memory.c"
#include "Win32File.c"
#include "BlockList.c"
#include "TextureStore.c"
#include "Input.c"
#include "Utf8.c"
#include "Strings.c"
#include "Image.c"
#include "Sdf.c"
#include "Atlas.c"
#include "Text.c"
#include "UiAtlas.c"
#include "Ui.c"
#include "UiDebug.c"
#include "Json.c"
#include "Ini.c"
#include "Rclone.c"
#include "RemoteFileSource.c"
#include "FileIndex.c"
#include "TransferDb.c"
#include "TransferManager.c"
#include "FolderTransfer.c"
#include "FileDelete.c"
#define STB_SPRINTF_IMPLEMENTATION // NOTE: The app gets it from Win32Platform.c, which the tests leave out.
#include "UiScript.c"
#undef STB_SPRINTF_IMPLEMENTATION // NOTE: One translation unit: only the first include implements it.
#include "DebugOverlay.c"

// NOTE: Rclone.c logs its errors.
void sysLog(LogLevel level, const char* format, ...)
{
    (void)level;
    va_list args;
    va_start(args, format);
    vprintf(format, args);
    va_end(args);
    printf("\n");
}

// NOTE: The tests have no GPU: textures live only in the renderer's store, emptied before each test.
static BlockAllocator g_TestTextureBlocks;
static TextureStore g_TestTextureStore;

u32 rCreateTexture(const char* name, const void* pixels, u32 width, u32 height, RenderFormat format)
{
    return texCreate(&g_TestTextureStore, name, pixels, width, height, format);
}

void rDestroyTexture(u32 texture)
{
    texDestroy(&g_TestTextureStore, texture);
}

u32 rCreateGrowableAtlas(const char* name, u32 width, u32 height, u32 maxHeight)
{
    return texCreateAtlas(&g_TestTextureStore, name, width, height, maxHeight);
}

b32 rGrowAtlas(u32 texture, u32 height)
{
    return texGrowAtlas(&g_TestTextureStore, texture, height);
}

static DrawRect g_TestUploadRect;
static u32 g_TestUploadCount;

void rUpdateAtlas(u32 texture, DrawRect rect, const u8* pixels)
{
    texWriteAtlas(&g_TestTextureStore, texture, rect, pixels);
    g_TestUploadRect = rect;
    g_TestUploadCount += 1;
}

const RenderTextureInfo* rGetTexture(u32 texture)
{
    return texGetInfo(&g_TestTextureStore, texture);
}

static void testDestroyTextures(void)
{
    for (u32 texture = RENDER_WHITE_TEXTURE + 1; texture < g_TestTextureStore.slotCount; texture += 1)
    {
        if (g_TestTextureStore.slots[texture].isLive)
        {
            texDestroy(&g_TestTextureStore, texture);
        }
    }
    // NOTE: Its sprites point to the atlas texture that is gone now.
    memset(&g_UiAtlas, 0, sizeof(g_UiAtlas));
}

// NOTE: DebugOverlay.c submits its list without a renderer in the tests.
void rSubmit(const DrawList* list)
{
    (void)list;
}

static b32 g_TestHasImprovedDistanceFields = 1;

void rSetImprovedDistanceFields(b32 isEnabled)
{
    g_TestHasImprovedDistanceFields = isEnabled;
}

// Tests.
enum { TESTS_COUNTER_START = __COUNTER__ };
#include "tests/BaseTests.c"
#include "tests/MemoryTests.c"
#include "tests/BlockListTests.c"
#include "tests/TextureStoreTests.c"
#include "tests/InputTests.c"
#include "tests/Utf8Tests.c"
#include "tests/StringsTests.c"
#include "tests/TextTests.c"
#include "tests/UiTests.c"
#include "tests/UiAtlasTests.c"
#include "tests/SdfTests.c"
#include "tests/JsonTests.c"
#include "tests/IniTests.c"
#include "tests/Win32FileTests.c"
#include "tests/RcloneTests.c"
#include "tests/DebugOverlayTests.c"
#include "tests/RemoteFileSourceTests.c"
#include "tests/FileIndexTests.c"
#include "tests/FileDeleteTests.c"
#include "tests/TransferTests.c"
#include "tests/FolderTransferTests.c"

static const TestCase g_Tests[] =
{
    TestEntry(BaseArrayCount),
    TestEntry(BaseSizeMacros),
    TestEntry(DemoRequire),
    TestEntry(MemoryPushAlignment),
    TestEntry(MemoryZeroStackIsEmpty),
    TestEntry(MemoryFillsExactly),
    TestEntry(MemoryPaddingDoesNotFit),
    TestEntry(MemoryRewind),
    TestEntry(MemoryNestedMarks),
    TestEntry(MemoryHugePushFails),
    TestEntry(MemoryUnalignedBase),
    TestEntry(MemoryReserveCommitsOnPush),
    TestEntry(MemoryReserveOddSize),
    TestEntry(MemoryReserveFails),
    TestEntry(MemoryScopeHooks),
    TestEntry(MemoryBlockCreateIsLazy),
    TestEntry(MemoryBlockZeroIsEmpty),
    TestEntry(MemoryBlockPageLayout),
    TestEntry(MemoryBlockReuseOrder),
    TestEntry(MemoryBlockInUseFlag),
    TestEntry(MemoryBlockBadFreeIgnored),
    TestEntry(MemoryBlockCountAndPurge),
    TestEntry(MemoryBlockManyIndependentPages),
    TestEntry(MemoryBlockReserveFails),
    TestEntry(MemoryBlockCommitFails),
    TestEntry(MemoryBlockLimit),
    TestEntry(BlockListLayout),
    TestEntry(BlockListAddressBoundary),
    TestEntry(BlockListEdits),
    TestEntry(BlockListGrowth),
    TestEntry(MemoryBlockSizeIsPageMultiple),
    TestEntry(TextureStoreWhite),
    TestEntry(TextureStoreCopiesPixels),
    TestEntry(TextureStoreRowsStayInBlocks),
    TestEntry(TextureStoreDestroyFreesBlocks),
    TestEntry(TextureStoreAtlasGrows),
    TestEntry(TextureStoreAtlasFailures),
    TestEntry(TextureStoreRowTooWide),
    TestEntry(TextureStoreSlotsRunOut),
    TestEntry(InputPressAndReleaseInOneUpdate),
    TestEntry(InputRepeatAndStrayRelease),
    TestEntry(InputEndUpdateKeepsHeldState),
    TestEntry(InputReleaseAll),
    TestEntry(InputCharCodepoints),
    TestEntry(InputCharDropsControlAndBrokenPairs),
    TestEntry(InputCharFullBuffer),
    TestEntry(InputKeyHelpers),
    TestEntry(Utf8DecodeValid),
    TestEntry(Utf8DecodeBroken),
    TestEntry(Utf8DecodeStaysInside),
    TestEntry(Utf8Encode),
    TestEntry(Utf8RoundTripAll),
    TestEntry(Utf8DecodeAllShortStrings),
    TestEntry(Utf8Steps),
    TestEntry(Utf8Cut),
    TestEntry(Utf8IsValid),
    TestEntry(Str8Compare),
    TestEntry(Str8Concatenate),
    TestEntry(Str8Formatting),
    TestEntry(Str8ParentPath),
    TestEntry(TextParseTag),
    TestEntry(TextMarkup),
    TestEntry(TextMarkupNesting),
    TestEntry(TextNonAscii),
    TestEntry(TextGlyphCache),
    TestEntry(TextAtlasGrows),
    TestEntry(TextFullAtlasClosesCache),
    TestEntry(TextFullTableClosesCache),
    TestEntry(TextFailedGrowthClosesCache),
    TestEntry(TextPrewarm),
    TestEntry(TextFonts),
    TestEntry(TextKerningMatchesFont),
    TestEntry(TextKerningGlyphLimit),
    TestEntry(TextKerningNoTables),
    TestEntry(TextKerningOutOfMemory),
    TestEntry(TextLines),
    TestEntry(TextAlign),
    TestEntry(TextClip),
    TestEntry(TextWidth),
    TestEntry(SpritePush),
    TestEntry(SpritePushNineSlices),
    TestEntry(UiBox),
    TestEntry(UiBoxLimits),
    TestEntry(UiAtlasLoadsIcons),
    TestEntry(UiAtlasGrows),
    TestEntry(UiAtlasFullOrMissingGivesPlaceholder),
    TestEntry(SdfSquare),
    TestEntry(SdfCircle),
    TestEntry(SdfNotSquare),
    TestEntry(UiHashKnownValues),
    TestEntry(UiIdsDependOnScope),
    TestEntry(UiLayoutColumnAndRow),
    TestEntry(UiWindowTabsAndSplit),
    TestEntry(UiLayoutEmptyRowTakesNoSpace),
    TestEntry(UiLayoutScalesWithDpi),
    TestEntry(UiLayoutHeightZeroFillsWindow),
    TestEntry(UiLayoutRowTakesTallestHeight),
    TestEntry(UiLayoutRowOverflowGivesZeroWidth),
    TestEntry(UiLayoutFractionalDpiFloors),
    TestEntry(UiLayoutRowInScrollview),
    TestEntry(UiScrollClipsAndMeasures),
    TestEntry(UiListMakesOnlyRowsInView),
    TestEntry(UiButtonClickInOneUpdate),
    TestEntry(UiCheckboxAndProgressBar),
    TestEntry(UiModalBlocksBackgroundInput),
    TestEntry(UiParentIsContainer),
    TestEntry(UiScriptParse),
    TestEntry(UiScriptDrivesWidgets),
    TestEntry(UiScriptMissingTargetFails),
    TestEntry(UiScriptNonAscii),
    TestEntry(UiScriptBadLineQuits),
    TestEntry(UiScriptExpectStopsAtFailure),
    TestEntry(UiScriptWait),
    TestEntry(UiScriptRunTimeout),
    TestEntry(UiScriptShot),
    TestEntry(UiScriptLocators),
    TestEntry(UiTextAndLabels),
    TestEntry(UiFieldInsertFiltersAndCuts),
    TestEntry(UiTextFieldFocus),
    TestEntry(UiTextFieldEditing),
    TestEntry(UiTextFieldPassword),
    TestEntry(UiTextFieldMultiline),
    TestEntry(UiTextFieldHitTest),
    TestEntry(UiTextFieldNonAscii),
    TestEntry(UiClipboardCut),
    TestEntry(UiTextFieldScrollsToCaret),
    TestEntry(UiScriptTextCommands),
    TestEntry(UiScriptFileWithout),
    TestEntry(IniRoundTrip),
    TestEntry(IniReadAndRejectInvalidWrites),
    TestEntry(ProtectTextAppIdNeverChanges),
    TestEntry(ProtectTextRoundTrip),
    TestEntry(ProtectTextRejectsBadInput),
    TestEntry(FileInfo),
    TestEntry(JsonPeekAcceptExpect),
    TestEntry(JsonFailureStopsIteration),
    TestEntry(JsonEmptyContainers),
    TestEntry(JsonMemberOrder),
    TestEntry(JsonRawKeys),
    TestEntry(JsonSkipValues),
    TestEntry(JsonSkipNested),
    TestEntry(JsonInvalidValues),
    TestEntry(JsonDepthLimit),
    TestEntry(JsonEmbeddedNul),
    TestEntry(JsonControlBytes),
    TestEntry(JsonUtf8Boundaries),
    TestEntry(JsonBool),
    TestEntry(JsonBadBool),
    TestEntry(JsonInteger),
    TestEntry(JsonNumber),
    TestEntry(JsonBadInteger),
    TestEntry(JsonStringUtf8),
    TestEntry(JsonStringEscapes),
    TestEntry(JsonStringSurrogates),
    TestEntry(JsonEscape),
    TestEntry(JsonWriteObjectLine),
    TestEntry(JsonReadObjectLine),
    TestEntry(JsonStringStackFull),
    TestEntry(JsonBadEscapes),
    TestEntry(JsonBadContainers),
    TestEntry(JsonJunk),
    TestEntry(JsonTruncatedReply),
    TestEntry(RcloneParsesTime),
    TestEntry(RcloneParsesExactTime),
    TestEntry(RcloneParseListReply),
    TestEntry(RcloneRefusesEmptyFolderNames),
    TestEntry(S3FixtureBadLines),
    TestEntry(RcloneInit),
    TestEntry(OverlayFont),
    TestEntry(OverlayF1Toggles),
    TestEntry(OverlayStatsText),
    TestEntry(OverlayMarks),
    TestEntry(OverlayTreemap),
    TestEntry(OverlayTileLabelsFit),
    TestEntry(OverlayTreeRowFits),
    TestEntry(OverlayWindowButtonIcons),
    TestEntry(OverlayStackSlotFreed),
    TestEntry(OverlayWindowScript),
    TestEntry(OverlayTextures),
    TestEntry(RemoteFileSourceLists),
    TestEntry(RemoteFileSourceListsBuckets),
    TestEntry(RemoteFileSourceListError),
    TestEntry(RemoteFileSourceRefusesEmptyPathParts),
    TestEntry(RemoteFileSourceCancel),
    TestEntry(FileIndexLoadsFromRemote),
    TestEntry(FileIndexOpensBucketRoot),
    TestEntry(FileIndexLeavingDirCancelsFetch),
    TestEntry(FileIndexCloseStopsFetch),
    TestEntry(FileIndexKeepsError),
    TestEntry(FileIndexSorts),
    TestEntry(FileIndexKeepsWhatFits),
    TestEntry(FileIndexKeepsPathsThatFit),
    TestEntry(FileDeleteFile),
    TestEntry(FileDeleteFolder),
    TestEntry(FileDeleteNotFound),
    TestEntry(FileDeleteErrors),
    TestEntry(FileDeleteFailedStarts),
    TestEntry(FileDeleteFreesStatsGroups),
    TestEntry(FileDeleteFolderWithoutName),
    TestEntry(FileDeleteCancels),
    TestEntry(FileDeleteUploadsDirMarkerFirst),
    TestEntry(FileDeleteDirMarkerFails),
    TestEntry(FileDeleteCancelsDirMarker),
    TestEntry(FileDeleteNeedsDirMarker),
    TestEntry(FileDeleteCutsError),
    TestEntry(TransferDbPending),
    TestEntry(TransferDbPathLimit),
    TestEntry(TransferDbRemoteName),
    TestEntry(TransferDbDamagedLines),
    TestEntry(TransferDbForeignFile),
    TestEntry(TransferDbLatest),
    TestEntry(TransferDbLatestSkipsMalformed),
    TestEntry(TransferManagerCopies),
    TestEntry(TransferManagerFails),
    TestEntry(TransferManagerProgress),
    TestEntry(TransferManagerCancelsRunning),
    TestEntry(TransferManagerCancelsWaiting),
    TestEntry(TransferManagerCancelsAll),
    TestEntry(TransferManagerCancelAllTooLate),
    TestEntry(TransferDbErrorText),
    TestEntry(TransferDbRetry),
    TestEntry(TransferManagerRetry),
    TestEntry(TransferDbClear),
    TestEntry(TransferManagerWraps),
    TestEntry(TransferManagerRestart),
    TestEntry(TransferManagerExisting),
    TestEntry(TransferManagerChecksUploads),
    TestEntry(TransferManagerChecksLocalFile),
    TestEntry(TransferManagerRefusesBadNames),
    TestEntry(TransferManagerCheckFails),
    TestEntry(TransferManagerCancelsCheck),
    TestEntry(TransferManagerPauses),
    TestEntry(TransferManagerPausesTooLate),
    TestEntry(TransferManagerCancelsPaused),
    TestEntry(TransferManagerPausesCheck),
    TestEntry(FolderUpload),
    TestEntry(FolderDownload),
    TestEntry(FolderDownloadBadFolderNames),
    TestEntry(FolderQueuesNothing),
};

// NOTE: MSVC has no unused-static-function warning in C, so count instead: every Test() bumped __COUNTER__ once.
_Static_assert(ArrayCount(g_Tests) == __COUNTER__ - TESTS_COUNTER_START - 1, "g_Tests must list every Test() exactly once");

static struct
{
    const char* testName;
    i32 failedCheckCount;
} g_Run;

b32 testCheck(b32 isPassed, const char* file, i32 line, const char* expression)
{
    if (!isPassed)
    {
        g_Run.failedCheckCount += 1;
        printf("FAIL %s %s(%d): %s\n", g_Run.testName, file, line, expression);
    }
    return isPassed;
}

b32 testCheckEq(i64 a, i64 b, const char* file, i32 line, const char* expressionA, const char* expressionB)
{
    if (a != b)
    {
        g_Run.failedCheckCount += 1;
        printf("FAIL %s %s(%d): %s == %s, got %lld != %lld\n",
            g_Run.testName, file, line, expressionA, expressionB, (long long)a, (long long)b);
    }
    return a == b;
}

int main(int argumentCount, char** arguments)
{
    // NOTE: Unbuffered, so the output up to a crash is not lost when stdout is a pipe.
    setvbuf(stdout, NULL, _IONBF, 0);

    // NOTE: The _Static_assert above checks the count; with no duplicates, every Test() is listed.
    for (u32 i = 0; i < ArrayCount(g_Tests); i += 1)
    {
        for (u32 j = i + 1; j < ArrayCount(g_Tests); j += 1)
        {
            // NOTE: Compare names, not procs: release links with identical-code folding, so empty tests share one address.
            if (strcmp(g_Tests[i].name, g_Tests[j].name) == 0)
            {
                printf("FAIL %s is listed twice in g_Tests\n", g_Tests[i].name);
                return 1;
            }
        }
    }

    SYSTEM_INFO systemInfo = {0};
    GetSystemInfo(&systemInfo);
    g_TestTextureBlocks = mmCreateBlockAllocator(RENDER_TEXTURE_BLOCK_ALLOCATION_SIZE, Megabytes(128), systemInfo.dwPageSize);
    b32 isTextureStoreReady = texInit(&g_TestTextureStore, &g_TestTextureBlocks);
    if (!isTextureStoreReady)
    {
        printf("FAIL can't create the white texture\n");
        return 1;
    }

    UiAtlas emptyUiAtlas = {0};
    const char* filter = argumentCount > 1 ? arguments[1] : "";
    i32 passedCount = 0;
    i32 failedCount = 0;
    for (u32 i = 0; i < ArrayCount(g_Tests); i += 1)
    {
        const TestCase* test = &g_Tests[i];
        if (!strstr(test->name, filter))
        {
            continue;
        }

        g_Run.testName = test->name;
        g_Run.failedCheckCount = 0;
        testDestroyTextures();
        g_UiAtlas = emptyUiAtlas;
        test->proc();

        if (g_Run.failedCheckCount)
        {
            failedCount += 1;
        }
        else
        {
            passedCount += 1;
            printf("PASS %s\n", test->name);
        }
    }

    mmReleaseBlockAllocator(&g_TestTextureBlocks);
    if (passedCount + failedCount == 0)
    {
        printf("No test matches \"%s\"\n", filter);
        return 1;
    }

    printf("%d passed, %d failed\n", passedCount, failedCount);
    return failedCount ? 1 : 0;
}
