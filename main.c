#define CloseWindow CloseWindowWin32
#define Rectangle RectangleWin32
#define ShowCursor ShowCursorWin32
#define DrawText DrawTextWin32
#define DrawTextEx DrawTextExWin32
#define LoadImage LoadImageWin32

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX

#include <windows.h>

#undef CloseWindow
#undef Rectangle
#undef ShowCursor
#undef DrawText
#undef DrawTextEx
#undef LoadImage

#include "raylib.h"

#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <string.h>
#include <threads.h>

#define MAX_LOAD_THREADS get_cpu_threads()

#define TARGET_FPS 60
#define STARTING_IMAGES_PER_FRAME 8
#define MIN_IMAGES_PER_FRAME 1
#define STABLE_FRAMES_REQUIRED 3
#define TARGET_FRAME_TIME (1.0 / (double)TARGET_FPS)
#define WORK_STUTTER_THRESHOLD (TARGET_FRAME_TIME * 0.93)
#define FRAME_STUTTER_THRESHOLD (TARGET_FRAME_TIME * 1.35)
#define SEVERE_STUTTER_THRESHOLD (TARGET_FRAME_TIME * 2.0)

int get_cpu_threads(void)
{
    static int cachedThreads = 0;
    if (cachedThreads > 0)
        return cachedThreads;

    SYSTEM_INFO sysinfo;
    GetSystemInfo(&sysinfo);

    if (sysinfo.dwNumberOfProcessors <= 1)
        cachedThreads = 1;
    else
        cachedThreads = (int)((sysinfo.dwNumberOfProcessors * 3) / 4);

    if (cachedThreads < 1)
        cachedThreads = 1;

    return cachedThreads;
}

// #define DEBUG

#ifdef DEBUG
#define PrintRunTime printRunTime()
#endif

clock_t programStart;
void printRunTime()
{
    clock_t currentRunTime = clock();
    printf("current run time: %lf\n", (double)(currentRunTime - programStart));
}

static const unsigned char refreshIconBytes[] = {
#embed "./assets/refreshicon.png"
};

int WINDOW_WIDTH = 1600;
int WINDOW_HEIGHT = 900;

typedef struct
{
    Texture2D texture;
    Rectangle rect;
    const char *name;
    float scale;
    bool loaded;
} CharacterCard;

typedef struct
{
    Rectangle rngButton;
    Vector2 refreshButton;
} Buttons;
Buttons buttons;

typedef struct
{
    int imagesPerFrame;
    int stableFrames;
    int postStableStutters;
    bool stabilized;
} LoadThrottleState;

typedef struct ImageLoadSession ImageLoadSession;

typedef struct
{
    thrd_t thread;
    cnd_t wakeCond;
    bool condInitialized;
    bool wake;
    bool created;
    ImageLoadSession *session;
} LoadWorkerSlot;

struct ImageLoadSession
{
    CharacterCard *cards;
    Image *images;
    int cardsCount;
    int nextLoadIndex;

    int batchNext;
    int batchEnd;
    int batchRemaining;
    bool stop;
    bool active;

    mtx_t mutex;
    cnd_t doneCond;
    bool syncInitialized;

    LoadWorkerSlot *workers;
    int workerCount;
    int maxCpuThreads;
};

float CARD_WIDTH = 200.0f;
int NUM_COLUMNS = 1;

static float BuildLayout(CharacterCard cards[], size_t count, int windowWidth, int *outNumCols, float *outCardWidth)
{
    int numCols = windowWidth / 200;
    if (numCols < 1)
        numCols = 1;

    float cardWidth = (float)windowWidth / (float)numCols;
    *outNumCols = numCols;
    *outCardWidth = cardWidth;

    float *colY = (float *)calloc((size_t)numCols, sizeof(float));
    if (colY == NULL)
        return 0.0f;

    for (size_t i = 0; i < count; i++)
    {
        float scaledHeight = cardWidth;
        float scale = 1.0f;

        if (cards[i].loaded)
        {
            scale = cardWidth / (float)cards[i].texture.width;
            scaledHeight = (float)cards[i].texture.height * scale;
        }

        int bestCol = 0;
        for (int c = 1; c < numCols; c++)
            if (colY[c] < colY[bestCol])
                bestCol = c;

        cards[i].scale = scale;
        cards[i].rect = (Rectangle){
            (float)bestCol * cardWidth,
            colY[bestCol],
            cardWidth,
            scaledHeight};

        colY[bestCol] += scaledHeight;
    }

    float maxHeight = 0.0f;
    for (int c = 0; c < numCols; c++)
        if (colY[c] > maxHeight)
            maxHeight = colY[c];

    free(colY);
    return maxHeight;
}

static void ComputeRngButtonRect(int windowWidth)
{
    float btnWidth = (windowWidth < 370) ? (float)windowWidth : 370.0f;

    buttons.rngButton = (Rectangle){((float)windowWidth - btnWidth) / 2.0f, 0.0f, btnWidth, 60.0f};
    buttons.refreshButton = (Vector2){(float)(windowWidth - 75), 10.0f};
}

int CHARACTER_COUNT = 0;

char **createImageArr(int *outCount)
{
    FilePathList files = LoadDirectoryFiles("./assets/images");

    char **character_names = calloc(files.count > 0 ? files.count : 1, sizeof(char *));
    if (character_names == NULL)
    {
        perror("Memory allocation failed");
        UnloadDirectoryFiles(files);
        exit(EXIT_FAILURE);
    }

    int count = 0;
    for (unsigned int i = 0; i < files.count; i++)
    {
        if (!IsPathFile(files.paths[i]))
            continue;

        const char *filename = GetFileName(files.paths[i]);
        character_names[count] = malloc(strlen(filename) + 1);
        if (character_names[count] == NULL)
        {
            perror("Memory allocation failed");
            for (int j = 0; j < count; j++)
                free(character_names[j]);
            free(character_names);
            UnloadDirectoryFiles(files);
            exit(EXIT_FAILURE);
        }

        strcpy(character_names[count], filename);
        count++;
    }

    UnloadDirectoryFiles(files);
    *outCount = count;
    return character_names;
}

static void FreeCharacters(CharacterCard **cards, char ***names, int *count)
{
    if (*cards != NULL)
    {
        for (int i = 0; i < *count; i++)
            if ((*cards)[i].texture.id != 0)
                UnloadTexture((*cards)[i].texture);

        free(*cards);
        *cards = NULL;
    }

    if (*names != NULL)
    {
        for (int i = 0; i < *count; i++)
            free((*names)[i]);

        free(*names);
        *names = NULL;
    }

    *count = 0;
}

static int LoadWorkerEntry(void *arg)
{
    LoadWorkerSlot *slot = (LoadWorkerSlot *)arg;
    ImageLoadSession *session = slot->session;
    char assetPath[512];

    while (true)
    {
        mtx_lock(&session->mutex);
        while (!slot->wake && !session->stop)
            cnd_wait(&slot->wakeCond, &session->mutex);

        if (session->stop)
        {
            mtx_unlock(&session->mutex);
            break;
        }

        slot->wake = false;

        while (session->batchNext < session->batchEnd)
        {
            int idx = session->batchNext++;
            mtx_unlock(&session->mutex);

            snprintf(assetPath, sizeof(assetPath), "./assets/images/%s", session->cards[idx].name);
            session->images[idx] = LoadImage(assetPath);

            mtx_lock(&session->mutex);
            session->batchRemaining--;
            if (session->batchRemaining == 0)
                cnd_signal(&session->doneCond);
        }

        mtx_unlock(&session->mutex);
    }

    return 0;
}

static void DestroyImageLoadSession(ImageLoadSession *session)
{
    if (session == NULL)
        return;

    if (session->syncInitialized)
    {
        if (session->workers != NULL && session->workerCount > 0)
        {
            mtx_lock(&session->mutex);
            session->stop = true;
            for (int w = 0; w < session->workerCount; w++)
            {
                if (session->workers[w].created)
                {
                    session->workers[w].wake = true;
                    cnd_signal(&session->workers[w].wakeCond);
                }
            }
            mtx_unlock(&session->mutex);

            for (int w = 0; w < session->workerCount; w++)
            {
                if (session->workers[w].created)
                    thrd_join(session->workers[w].thread, NULL);
                if (session->workers[w].condInitialized)
                    cnd_destroy(&session->workers[w].wakeCond);
            }
        }

        cnd_destroy(&session->doneCond);
        mtx_destroy(&session->mutex);
        session->syncInitialized = false;
    }

    if (session->workers != NULL)
    {
        free(session->workers);
        session->workers = NULL;
    }

    if (session->images != NULL)
    {
        for (int i = 0; i < session->cardsCount; i++)
        {
            if (session->images[i].data != NULL)
                UnloadImage(session->images[i]);
        }
        free(session->images);
        session->images = NULL;
    }

    memset(session, 0, sizeof(*session));
}

static void InitImageLoadSession(ImageLoadSession *session, CharacterCard *cards, int cardsCount, int maxImagesPerFrame)
{
    DestroyImageLoadSession(session);

    if (cardsCount <= 0 || cards == NULL)
        return;

    session->cards = cards;
    session->cardsCount = cardsCount;
    session->nextLoadIndex = 0;
    session->active = true;
    session->maxCpuThreads = MAX_LOAD_THREADS;

    session->images = (Image *)calloc((size_t)cardsCount, sizeof(Image));
    if (session->images == NULL)
    {
        perror("Memory allocation failed");
        exit(EXIT_FAILURE);
    }

    // Only create as many worker threads as needed for the largest batch and available cores.
    int maxBatchPossible = (cardsCount < maxImagesPerFrame) ? cardsCount : maxImagesPerFrame;
    if (maxBatchPossible < 1)
        maxBatchPossible = 1;

    int desiredTotalThreads = (maxBatchPossible < session->maxCpuThreads) ? maxBatchPossible : session->maxCpuThreads;
    int desiredWorkers = (desiredTotalThreads > 1) ? (desiredTotalThreads - 1) : 0;

    if (desiredWorkers > 0 && mtx_init(&session->mutex, mtx_plain) == thrd_success)
    {
        if (cnd_init(&session->doneCond) == thrd_success)
        {
            session->syncInitialized = true;
            session->workers = (LoadWorkerSlot *)calloc((size_t)desiredWorkers, sizeof(LoadWorkerSlot));
            if (session->workers != NULL)
            {
                session->workerCount = desiredWorkers;
                for (int w = 0; w < desiredWorkers; w++)
                {
                    session->workers[w].session = session;
                    session->workers[w].wake = false;
                    if (cnd_init(&session->workers[w].wakeCond) == thrd_success)
                    {
                        session->workers[w].condInitialized = true;
                        if (thrd_create(&session->workers[w].thread, LoadWorkerEntry, &session->workers[w]) == thrd_success)
                            session->workers[w].created = true;
                    }
                }
            }
        }
        else
        {
            mtx_destroy(&session->mutex);
        }
    }
}

static int LoadNextImageBatch(ImageLoadSession *session, int maxBatchCount)
{
    if (session == NULL || !session->active || session->nextLoadIndex >= session->cardsCount)
        return 0;

    int remaining = session->cardsCount - session->nextLoadIndex;
    int batchCount = (remaining < maxBatchCount) ? remaining : maxBatchCount;
    if (batchCount <= 0)
        return 0;

    int startIdx = session->nextLoadIndex;
    int endIdx = startIdx + batchCount;

    // Wake only as many worker threads as necessary for this frame's batch.
    int neededTotalThreads = (batchCount < session->maxCpuThreads) ? batchCount : session->maxCpuThreads;
    int neededWorkers = (neededTotalThreads > 1) ? (neededTotalThreads - 1) : 0;

    if (session->syncInitialized && neededWorkers > 0 && session->workers != NULL)
    {
        mtx_lock(&session->mutex);
        session->batchNext = startIdx;
        session->batchEnd = endIdx;
        session->batchRemaining = batchCount;

        int woken = 0;
        for (int w = 0; w < session->workerCount && woken < neededWorkers; w++)
        {
            if (session->workers[w].created)
            {
                session->workers[w].wake = true;
                cnd_signal(&session->workers[w].wakeCond);
                woken++;
            }
        }
        mtx_unlock(&session->mutex);

        char assetPath[512];
        while (true)
        {
            mtx_lock(&session->mutex);
            if (session->batchNext >= session->batchEnd)
            {
                mtx_unlock(&session->mutex);
                break;
            }
            int idx = session->batchNext++;
            mtx_unlock(&session->mutex);

            snprintf(assetPath, sizeof(assetPath), "./assets/images/%s", session->cards[idx].name);
            session->images[idx] = LoadImage(assetPath);

            mtx_lock(&session->mutex);
            session->batchRemaining--;
            if (session->batchRemaining == 0)
                cnd_signal(&session->doneCond);
            mtx_unlock(&session->mutex);
        }

        mtx_lock(&session->mutex);
        while (session->batchRemaining > 0)
            cnd_wait(&session->doneCond, &session->mutex);
        mtx_unlock(&session->mutex);
    }
    else
    {
        char assetPath[512];
        for (int idx = startIdx; idx < endIdx; idx++)
        {
            snprintf(assetPath, sizeof(assetPath), "./assets/images/%s", session->cards[idx].name);
            session->images[idx] = LoadImage(assetPath);
        }
    }

    for (int idx = startIdx; idx < endIdx; idx++)
    {
        if (session->images[idx].data != NULL)
        {
            session->cards[idx].texture = LoadTextureFromImage(session->images[idx]);
            session->cards[idx].loaded = (session->cards[idx].texture.id != 0 && session->cards[idx].texture.width > 0);
            UnloadImage(session->images[idx]);
            session->images[idx] = (Image){0};
        }
        else
        {
            session->cards[idx].loaded = false;
        }
    }

    session->nextLoadIndex = endIdx;

    if (session->nextLoadIndex >= session->cardsCount)
    {
        int totalLoadedCards = session->cardsCount;
        DestroyImageLoadSession(session);
#ifdef DEBUG
        PrintRunTime;
        printf("Finished loading %d cards\n", totalLoadedCards);
#else
        (void)totalLoadedCards;
#endif
    }

    return batchCount;
}

static void UpdateLoadThrottle(
    LoadThrottleState *throttle,
    int loadedThisFrame,
    double workTime,
    double frameDuration,
    bool isFirstFrame)
{
    if (loadedThisFrame <= 0)
        return;

    bool severeStutter = (workTime > SEVERE_STUTTER_THRESHOLD) ||
                         (!isFirstFrame && frameDuration > SEVERE_STUTTER_THRESHOLD);
    bool stutter = severeStutter ||
                   (workTime > WORK_STUTTER_THRESHOLD) ||
                   (!isFirstFrame && frameDuration > FRAME_STUTTER_THRESHOLD);

    if (!throttle->stabilized)
    {
        if (stutter)
        {
            throttle->stableFrames = 0;

            int reduced = severeStutter ? (loadedThisFrame / 2) : (loadedThisFrame - 1);
            if (reduced < MIN_IMAGES_PER_FRAME)
                reduced = MIN_IMAGES_PER_FRAME;

            if (reduced < throttle->imagesPerFrame)
            {
                throttle->imagesPerFrame = reduced;
#ifdef DEBUG
                printf("Frame stutter (work: %.2fms, total: %.2fms) -> images/frame = %d\n",
                       workTime * 1000.0, frameDuration * 1000.0, throttle->imagesPerFrame);
#endif
            }

            if (throttle->imagesPerFrame <= MIN_IMAGES_PER_FRAME)
            {
                throttle->imagesPerFrame = MIN_IMAGES_PER_FRAME;
                throttle->stabilized = true;
#ifdef DEBUG
                printf("Images/frame stabilized at %d\n", throttle->imagesPerFrame);
#endif
            }
        }
        else if (loadedThisFrame == throttle->imagesPerFrame)
        {
            throttle->stableFrames++;
            if (throttle->stableFrames >= STABLE_FRAMES_REQUIRED)
            {
                throttle->stabilized = true;
#ifdef DEBUG
                printf("Images/frame stabilized at %d\n", throttle->imagesPerFrame);
#endif
            }
        }
    }
    else if (throttle->imagesPerFrame > MIN_IMAGES_PER_FRAME)
    {
        if (stutter)
        {
            throttle->postStableStutters++;
            if (throttle->postStableStutters >= 2)
            {
                int reduced = severeStutter ? (loadedThisFrame / 2) : (loadedThisFrame - 1);
                if (reduced < MIN_IMAGES_PER_FRAME)
                    reduced = MIN_IMAGES_PER_FRAME;

                if (reduced < throttle->imagesPerFrame)
                {
                    throttle->imagesPerFrame = reduced;
                    throttle->postStableStutters = 0;
                    throttle->stableFrames = 0;
                    throttle->stabilized = (throttle->imagesPerFrame <= MIN_IMAGES_PER_FRAME);
#ifdef DEBUG
                    printf("Post-stabilization stutter -> images/frame = %d\n", throttle->imagesPerFrame);
#endif
                }
            }
        }
        else
        {
            throttle->postStableStutters = 0;
        }
    }
}

static void RefreshCharacters(
    CharacterCard **cards,
    char ***names,
    int *cardsCount,
    int *selectedIndex,
    int windowWidth,
    int windowHeight,
    float *totalHeight,
    float *maxScroll,
    float *scrollY,
    ImageLoadSession *loadSession,
    int imagesPerFrame)
{
    char prevSelected[256] = {0};
    bool hadSelection = (*selectedIndex >= 0 && *selectedIndex < *cardsCount && *cards != NULL);
    if (hadSelection)
        snprintf(prevSelected, sizeof(prevSelected), "%s", (*cards)[*selectedIndex].name);

    DestroyImageLoadSession(loadSession);
    FreeCharacters(cards, names, cardsCount);

    *names = createImageArr(cardsCount);

    if (*cardsCount > 0)
    {
        *cards = (CharacterCard *)calloc((size_t)(*cardsCount), sizeof(CharacterCard));
        if (*cards == NULL)
        {
            perror("Memory allocation failed");
            exit(EXIT_FAILURE);
        }

        for (int i = 0; i < *cardsCount; i++)
            (*cards)[i].name = (*names)[i];

        InitImageLoadSession(loadSession, *cards, *cardsCount, imagesPerFrame);
    }

    *selectedIndex = -1;
    if (hadSelection)
        for (int i = 0; i < *cardsCount; i++)
            if (strcmp((*cards)[i].name, prevSelected) == 0)
            {
                *selectedIndex = i;
                break;
            }

    *totalHeight = BuildLayout(*cards, (size_t)(*cardsCount), windowWidth, &NUM_COLUMNS, &CARD_WIDTH);
    *maxScroll = (*totalHeight > (float)windowHeight) ? (*totalHeight - (float)windowHeight) : 0.0f;
    if (*scrollY > *maxScroll)
        *scrollY = *maxScroll;
}

void printCurrentImage(CharacterCard *cards, int selectedIndex)
{
    FILE *currentImage = fopen("currentimage.txt", "w");
    if (currentImage != NULL)
    {
        fprintf(currentImage, "%s", cards[selectedIndex].name);
        fclose(currentImage);
    }
}

int main(void)
{
    programStart = clock();

#ifdef DEBUG
    printf("AMOUNT OF MACHINE'S CPU CORES: %d\n", MAX_LOAD_THREADS);
#else
    freopen("log.txt", "w", stdout);
#endif

    FILE *initFile = fopen("currentimage.txt", "w");
    if (initFile != NULL)
        fclose(initFile);

    srand((unsigned int)time(NULL));
    SetConfigFlags(FLAG_WINDOW_TRANSPARENT | FLAG_WINDOW_RESIZABLE | FLAG_WINDOW_HIDDEN);

    InitWindow(WINDOW_WIDTH, WINDOW_HEIGHT, "ChangeHitCounterOverlayBackground");
    SetTargetFPS(TARGET_FPS);

    WINDOW_WIDTH = GetScreenWidth();
    WINDOW_HEIGHT = GetScreenHeight();

    char **CHARACTER_NAMES = NULL;
    CharacterCard *cards = NULL;
    float totalHeight = 0.0f;
    float maxScroll = 0.0f;
    float scrollY = 0.0f;
    int selectedIndex = -1;

    Image refreshImg = LoadImageFromMemory(".png", refreshIconBytes, (int)sizeof refreshIconBytes);
    Texture2D refresh = LoadTextureFromImage(refreshImg); // 214 x 236
    UnloadImage(refreshImg);

    ImageLoadSession loadSession = {0};
    LoadThrottleState loadThrottle = {
        .imagesPerFrame = STARTING_IMAGES_PER_FRAME,
        .stableFrames = 0,
        .postStableStutters = 0,
        .stabilized = false};

    RefreshCharacters(
        &cards,
        &CHARACTER_NAMES,
        &CHARACTER_COUNT,
        &selectedIndex,
        WINDOW_WIDTH,
        WINDOW_HEIGHT,
        &totalHeight,
        &maxScroll,
        &scrollY,
        &loadSession,
        loadThrottle.imagesPerFrame);

    ComputeRngButtonRect(WINDOW_WIDTH);
    Rectangle rngButton = buttons.rngButton;
    Vector2 refreshButton = buttons.refreshButton;

    bool rngHover = false;
    bool refreshHover = false;

    bool firstframe = true;

    while (!WindowShouldClose())
    {
        double frameStart = GetTime();
        bool resizedThisFrame = false;
        bool refreshedThisFrame = false;

        int loadedThisFrame = LoadNextImageBatch(&loadSession, loadThrottle.imagesPerFrame);
        if (loadedThisFrame > 0)
        {
            totalHeight = BuildLayout(cards, (size_t)CHARACTER_COUNT, WINDOW_WIDTH, &NUM_COLUMNS, &CARD_WIDTH);
            maxScroll = (totalHeight > (float)WINDOW_HEIGHT) ? (totalHeight - (float)WINDOW_HEIGHT) : 0.0f;
            if (scrollY > maxScroll)
                scrollY = maxScroll;
        }

        BeginDrawing();

        int currentWidth = GetScreenWidth();
        int currentHeight = GetScreenHeight();

        if (currentWidth != WINDOW_WIDTH || currentHeight != WINDOW_HEIGHT)
        {
            resizedThisFrame = true;
            WINDOW_WIDTH = currentWidth;
            WINDOW_HEIGHT = currentHeight;

            totalHeight = BuildLayout(cards, (size_t)CHARACTER_COUNT, WINDOW_WIDTH, &NUM_COLUMNS, &CARD_WIDTH);
            maxScroll = (totalHeight > (float)WINDOW_HEIGHT) ? (totalHeight - (float)WINDOW_HEIGHT) : 0.0f;
            if (scrollY > maxScroll)
                scrollY = maxScroll;

            ComputeRngButtonRect(WINDOW_WIDTH);
            rngButton = buttons.rngButton;
            refreshButton = buttons.refreshButton;
        }

        float wheel = GetMouseWheelMove();
        if (wheel != 0.0f && maxScroll > 0.0f)
        {
            scrollY -= wheel * 40.0f;
            if (scrollY < 0.0f)
                scrollY = 0.0f;
            if (scrollY > maxScroll)
                scrollY = maxScroll;
        }

        Vector2 mouse = GetMousePosition();
        int hoveredIndex = -1;
        rngHover = IsCursorOnScreen() && CheckCollisionPointRec(mouse, rngButton);
        refreshHover = IsCursorOnScreen() && CheckCollisionPointCircle(mouse, (Vector2){buttons.refreshButton.x + 30, buttons.refreshButton.y + 30}, 30.0f);

        if (IsCursorOnScreen() && !rngHover && !refreshHover)
        {
            for (size_t i = 0; i < (size_t)CHARACTER_COUNT; i++)
            {
                Rectangle drawRect = cards[i].rect;
                drawRect.y -= scrollY;

                if (CheckCollisionPointRec(mouse, drawRect))
                {
                    hoveredIndex = (int)i;
                    break;
                }
            }
        }

        if (hoveredIndex >= 0 && IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && !rngHover && !refreshHover && hoveredIndex != selectedIndex)
        {
            selectedIndex = hoveredIndex;
            printCurrentImage(cards, selectedIndex);
        }
        else if (rngHover && IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && CHARACTER_COUNT > 0)
        {
            int current = selectedIndex;

            if (CHARACTER_COUNT == 1)
                selectedIndex = 0;
            else
                do
                    selectedIndex = rand() % CHARACTER_COUNT;
                while (current == selectedIndex);

            printCurrentImage(cards, selectedIndex);
        }
        else if ((IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && refreshHover) || IsKeyPressed(KEY_R))
        {
            refreshedThisFrame = true;
            RefreshCharacters(
                &cards,
                &CHARACTER_NAMES,
                &CHARACTER_COUNT,
                &selectedIndex,
                WINDOW_WIDTH,
                WINDOW_HEIGHT,
                &totalHeight,
                &maxScroll,
                &scrollY,
                &loadSession,
                loadThrottle.imagesPerFrame);
        }

        ClearBackground(BLANK);

        for (size_t i = 0; i < (size_t)CHARACTER_COUNT; i++)
        {
            Rectangle drawRect = cards[i].rect;
            drawRect.y -= scrollY;

            if (drawRect.y + drawRect.height < 0.0f || drawRect.y > (float)WINDOW_HEIGHT)
                continue;

            if (cards[i].loaded)
                DrawTextureEx(cards[i].texture, (Vector2){drawRect.x, drawRect.y}, 0.0f, cards[i].scale, WHITE);
            else
                DrawRectangleRec(drawRect, LIGHTGRAY);

            DrawRectangle(
                (int)drawRect.x,
                (int)(drawRect.y + drawRect.height - 24.0f),
                (int)drawRect.width,
                24,
                Fade(BLACK, 0.65f));
            DrawText(cards[i].name, (int)drawRect.x + 6, (int)(drawRect.y + drawRect.height - 20.0f), 16, WHITE);

            Color borderColor = BLACK;
            if ((int)i == selectedIndex)
                borderColor = GREEN;
            else if ((int)i == hoveredIndex)
                borderColor = PINK;

            DrawRectangleLinesEx(drawRect, 4.0f, borderColor);
        }

        if (rngHover)
        {
            DrawRectangleGradientEx(rngButton, PINK, PINK, RAYWHITE, RAYWHITE);
            DrawText("Feeling Lucky", (int)rngButton.x + 10, (int)rngButton.y + 5, 50, BLACK);
        }
        else
        {
            DrawRectangleGradientEx(rngButton, RAYWHITE_HALF, RAYWHITE_HALF, PINK_HALF, PINK_HALF);
            DrawText("Feeling Lucky", (int)rngButton.x + 10, (int)rngButton.y + 5, 50, BLACK);
        }

        DrawTextureEx(refresh, (Vector2){refreshButton.x, refreshButton.y}, 0.0f, 0.25f, WHITE);
        if (refreshHover)
            DrawTextureEx(refresh, (Vector2){refreshButton.x, refreshButton.y}, 0.0f, 0.25f, PINK);

        double workTime = GetTime() - frameStart;
        EndDrawing();
        double frameDuration = GetTime() - frameStart;

        if (loadedThisFrame > 0 && !resizedThisFrame && !refreshedThisFrame)
            UpdateLoadThrottle(&loadThrottle, loadedThisFrame, workTime, frameDuration, firstframe);

        if (firstframe)
        {
            firstframe = false;
            ClearWindowState(FLAG_WINDOW_HIDDEN);
        }
    }

    DestroyImageLoadSession(&loadSession);
    FreeCharacters(&cards, &CHARACTER_NAMES, &CHARACTER_COUNT);
    UnloadTexture(refresh);

    CloseWindow();

    return 0;
}