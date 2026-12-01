#include "screen.h"

#include <cmath>
#include <cstdio>

#include "canvas.h"
#include "font.h"

namespace VolumeCheck {

int NextGolden(int value, int direction)
{
    for (int at = value + direction; at >= kLowest && at <= kUnity; at += direction)
        if (Golden(at)) return at;
    return value;
}

int QuickCeiling(const View& view)
{
    return view.mark[1] >= 0 ? view.mark[1] : kQuickCeiling;
}

int NextVolume(const View& view, int direction, bool jump, bool& refused)
{
    refused = false;
    const int ceiling = QuickCeiling(view);
    int next = view.volume + direction;
    if (jump)
    {
        const int golden = NextGolden(view.volume, direction);
        if (direction < 0 || golden <= ceiling) next = golden;
        else if (view.volume >= ceiling)
        {
            refused = true;
            next = view.volume;
        }
        else next = ceiling;  // up to the ceiling, no further
    }
    return next < kLowest ? kLowest : next > kUnity ? kUnity : next;
}

bool CalmRise(const View& view, int direction)
{
    return direction > 0 && view.volume >= QuickCeiling(view);
}

int RampToward(int applied, int target)
{
    const int gap = target - applied;
    return applied + (gap > kRampPerFrame ? kRampPerFrame : gap < -kRampPerFrame ? -kRampPerFrame : gap);
}

namespace {

constexpr uint16_t kGreen = static_cast<uint16_t>((72 >> 3) << 11 | (224 >> 2) << 5 | (112 >> 3));  // Play green

void Centre(uint16_t* frame, const Font& font, int y, const char* text, uint16_t colour)
{
    DrawText(frame, font, (kWidth - TextWidth(font, text)) / 2, y, text, colour);
}

void Db(char* out, std::size_t size, int value)
{
    const int half = (value - kUnity);  // half-dB steps, never above 0
    std::snprintf(out, size, "%s%d.%d", half < 0 ? "-" : "", (half < 0 ? -half : half) / 2, (half < 0 ? -half : half) % 2 * 5);
}

constexpr int kBarLeft = 12;
}  // namespace

const char* const kHint = "ADD SUB 调  FN 到绿点  1 2 标记  空格 暂停";

namespace {
constexpr int kBarWidth = kWidth - 24;
int BarX(int value) { return kBarLeft + (value - kLowest) * (kBarWidth - 1) / (kUnity - kLowest); }

}  // namespace

void Draw(uint16_t* frame, const View& view)
{
    FillRect(frame, 0, 0, kWidth, kHeight, kBlack);
    DrawText(frame, kSmall, 8, 2, "音量测试", kText);
    char state[48];
    std::snprintf(state, sizeof(state), "锯齿波 %.0f dBFS %s", static_cast<double>(view.musicRmsDb), view.playing ? "播放中" : "已暂停");
    DrawText(frame, kSmall, kWidth - 8 - TextWidth(kSmall, state), 2, state, view.playing ? kText : kDim);

    // The level: -37.5 dB, large, centred as one.
    char number[16];
    Db(number, sizeof(number), view.volume);
    const int numberWidth = TextWidth(kBig, number);
    const int unitWidth = TextWidth(kMedium, "dB");
    const int x = (kWidth - numberWidth - 6 - unitWidth) / 2;
    const bool golden = Golden(view.volume);
    DrawText(frame, kBig, x, 21, number, golden ? kGreen : kWhite);
    DrawText(frame, kMedium, x + numberWidth + 6, 21 + kBig.height - kMedium.height - 1, "dB", golden ? kGreen : kDim);

    char line[64];
    if (golden)
        std::snprintf(line, sizeof(line), "寄存器 %d · 倍率 ×1/%ld · 推荐", view.volume, 1L << GoldenShift(view.volume));
    else
        std::snprintf(line, sizeof(line), "寄存器 %d · 倍率 ×%.3g", view.volume,
                      static_cast<double>(std::pow(10.0f, RegisterDb(view.volume) / 20.0f)));
    Centre(frame, kTiny, 58, line, golden ? kGreen : kDim);

    // Where it is in the DAC's range, the marks as ticks with their number above.
    const int barY = 78;
    FillRect(frame, kBarLeft, barY, kBarWidth, 4, kFaint);
    FillRect(frame, kBarLeft, barY, BarX(view.volume) - kBarLeft + 1, 4, kText);
    for (int value = kUnity; value >= kLowest; value -= 12) FillRect(frame, BarX(value), barY - 4, 1, 4, kGreen);
    for (int index = 0; index < 2; ++index)
    {
        if (view.mark[index] < 0) continue;
        const int tick = BarX(view.mark[index]);
        FillRect(frame, tick, barY - 2, 1, 9, kWhite);
        DrawText(frame, kTiny, tick - 3, barY + 8, index == 0 ? "1" : "2", kWhite);
    }

    // The marks.
    for (int index = 0; index < 2; ++index)
    {
        char text[48];
        if (view.mark[index] < 0)
            std::snprintf(text, sizeof(text), "%d %s 未标记", index + 1, index == 0 ? "最小可听" : "最舒服");
        else
        {
            char db[16];
            Db(db, sizeof(db), view.mark[index]);
            std::snprintf(text, sizeof(text), "%d %s %s", index + 1, index == 0 ? "最小可听" : "最舒服", db);
        }
        const uint16_t colour = view.mark[index] < 0 ? kDim : kText;
        if (index == 0) DrawText(frame, kSmall, 8, 101, text, colour);
        else DrawText(frame, kSmall, kWidth - 8 - TextWidth(kSmall, text), 101, text, colour);
    }

    FillRect(frame, 0, 119, kWidth, 1, kShade);
    if (view.toast != nullptr) Centre(frame, kSmall, 120, view.toast, kWhite);
    else Centre(frame, kTiny, 121, kHint, kDim);
}

}  // namespace VolumeCheck
