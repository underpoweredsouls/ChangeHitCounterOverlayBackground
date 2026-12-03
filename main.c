#include "raylib.h"
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <string.h>
#include <threads.h>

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

typedef struct
{
    CharacterCard *cards;
    Image *images;
    int count;
    int nextIndex;
    mtx_t mutex;
} ImageLoadJob;

static int LoadImagesWorker(void *arg)
{
    ImageLoadJob *job = (ImageLoadJob *)arg;
    char assetPath[300];

    while (true)
    {
        mtx_lock(&job->mutex);
        int idx = job->nextIndex++;
        mtx_unlock(&job->mutex);

        if (idx >= job->count)
            break;

        snprintf(assetPath, sizeof(assetPath), "./assets/images/%s", job->cards[idx].name);
        job->images[idx] = LoadImage(assetPath);
    }

    return 0;
}

static void RefreshCharacters(
    CharacterCard **cards,
    char ***names,
    int *count,
    int *selectedIndex,
    int windowWidth,
    int windowHeight,
    float *totalHeight,
    float *maxScroll,
    float *scrollY)
{
    char prevSelected[256] = {0};
    bool hadSelection = (*selectedIndex >= 0 && *selectedIndex < *count && *cards != NULL);
    if (hadSelection)
        snprintf(prevSelected, sizeof(prevSelected), "%s", (*cards)[*selectedIndex].name);

    FreeCharacters(cards, names, count);

    *names = createImageArr(count);

    if (*count > 0)
    {
        *cards = (CharacterCard *)calloc((size_t)(*count), sizeof(CharacterCard));
        if (*cards == NULL)
        {
            perror("Memory allocation failed");
            exit(EXIT_FAILURE);
        }

        Image *images = (Image *)calloc((size_t)(*count), sizeof(Image));
        if (images == NULL)
        {
            perror("Memory allocation failed");
            exit(EXIT_FAILURE);
        }

        for (int i = 0; i < *count; i++)
            (*cards)[i].name = (*names)[i];

        ImageLoadJob job = {
            .cards = *cards,
            .images = images,
            .count = *count,
            .nextIndex = 0};

        if (mtx_init(&job.mutex, mtx_plain) == thrd_success)
        {
            enum
            {
                MAX_LOAD_THREADS = 8
            };
            int totalWorkers = (*count < MAX_LOAD_THREADS) ? *count : MAX_LOAD_THREADS;
            thrd_t threads[MAX_LOAD_THREADS];
            int created = 0;

            for (int t = 0; t < totalWorkers - 1; t++)
                if (thrd_create(&threads[created], LoadImagesWorker, &job) == thrd_success)
                    created++;

            LoadImagesWorker(&job);

            for (int t = 0; t < created; t++)
                thrd_join(threads[t], NULL);

            mtx_destroy(&job.mutex);
        }
        else
        {
            char assetPath[300];
            for (int i = 0; i < *count; i++)
            {
                snprintf(assetPath, sizeof(assetPath), "./assets/images/%s", (*cards)[i].name);
                images[i] = LoadImage(assetPath);
            }
        }

        for (int i = 0; i < *count; i++)
        {
            if (images[i].data != NULL)
            {
                (*cards)[i].texture = LoadTextureFromImage(images[i]);
                (*cards)[i].loaded = ((*cards)[i].texture.id != 0 && (*cards)[i].texture.width > 0);
                UnloadImage(images[i]);
            }
            else
                (*cards)[i].loaded = false;
        }

        free(images);
    }

    *selectedIndex = -1;
    if (hadSelection)
        for (int i = 0; i < *count; i++)
            if (strcmp((*cards)[i].name, prevSelected) == 0)
            {
                *selectedIndex = i;
                break;
            }

    *totalHeight = BuildLayout(*cards, (size_t)(*count), windowWidth, &NUM_COLUMNS, &CARD_WIDTH);
    *maxScroll = (*totalHeight > (float)windowHeight) ? (*totalHeight - (float)windowHeight) : 0.0f;
    if (*scrollY > *maxScroll)
        *scrollY = *maxScroll;
}

void printCurrentImage(CharacterCard *cards, int selectedIndex)
{
    FILE *currentImage = fopen("currentimage.txt", "w");

    rewind(currentImage);
    fprintf(currentImage, "%s", (char *)cards[selectedIndex].name);
    fclose(currentImage);
}

int main(void)
{
    freopen("log.txt", "w", stdout);

    fopen("currentimage.txt", "w");

    srand((unsigned int)time(NULL));
    SetConfigFlags(FLAG_WINDOW_TRANSPARENT | FLAG_WINDOW_RESIZABLE | FLAG_WINDOW_HIDDEN);

    InitWindow(WINDOW_WIDTH, WINDOW_HEIGHT, "process");
    SetTargetFPS(30);

    WINDOW_WIDTH = GetScreenWidth();
    WINDOW_HEIGHT = GetScreenHeight();

    char **CHARACTER_NAMES = NULL;
    CharacterCard *cards = NULL;
    float totalHeight = 0.0f;
    float maxScroll = 0.0f;
    float scrollY = 0.0f;
    int selectedIndex = -1;

    Texture2D refresh = LoadTextureFromImage(LoadImageFromMemory(".png", refreshIconBytes, (int)sizeof refreshIconBytes)); // 214 x 236

    RefreshCharacters(
        &cards,
        &CHARACTER_NAMES,
        &CHARACTER_COUNT,
        &selectedIndex,
        WINDOW_WIDTH,
        WINDOW_HEIGHT,
        &totalHeight,
        &maxScroll,
        &scrollY);

    ComputeRngButtonRect(WINDOW_WIDTH);
    Rectangle rngButton = buttons.rngButton;
    Vector2 refreshButton = buttons.refreshButton;

    bool rngHover = false;
    bool refreshHover = false;

    bool firstframe = true;

    while (!WindowShouldClose())
    {
        int currentWidth = GetScreenWidth();
        int currentHeight = GetScreenHeight();

        if (currentWidth != WINDOW_WIDTH || currentHeight != WINDOW_HEIGHT)
        {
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
            RefreshCharacters(
                &cards,
                &CHARACTER_NAMES,
                &CHARACTER_COUNT,
                &selectedIndex,
                WINDOW_WIDTH,
                WINDOW_HEIGHT,
                &totalHeight,
                &maxScroll,
                &scrollY);
        }

        BeginDrawing();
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

        EndDrawing();

        if (firstframe)
        {
            firstframe = false;
            ClearWindowState(FLAG_WINDOW_HIDDEN);
        }
    }

    FreeCharacters(&cards, &CHARACTER_NAMES, &CHARACTER_COUNT);
    UnloadTexture(refresh);

    CloseWindow();

    return 0;
}