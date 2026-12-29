#include "WorldDialog.h"
#include "WorldDialogIds.h"
#include "Assets/BlockTiles.h"
#include <charconv>
#include <stdexcept>
#include <string>

namespace {
    std::string Field(HWND dialog, int id) {
        char text[32]{};
        if (GetWindowTextLengthW(GetDlgItem(dialog, id)) >= static_cast<int>(sizeof(text)))
            throw std::invalid_argument("Number too long.");
        GetDlgItemTextA(dialog, id, text, sizeof(text));
        return text;
    }

    int Number(HWND dialog, int id) {
        const auto text = Field(dialog, id);
        int value;
        const auto end = text.data() + text.size();
        const auto parsed = std::from_chars(text.data(), end, value);
        if (parsed.ec != std::errc{} || parsed.ptr != end)
            throw std::invalid_argument("Enter a whole number in each field.");
        return value;
    }

    INT_PTR CALLBACK WorldProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        if (msg == WM_INITDIALOG) {
            SetWindowLongPtrW(hwnd, DWLP_USER, lParam);
            const auto& config = *reinterpret_cast<const Voxels::WorldConfig*>(lParam);
            const auto& w = config.world;
            SendDlgItemMessageW(hwnd, IDC_GENERATOR, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"1 · Базовый"));
            SendDlgItemMessageW(hwnd, IDC_GENERATOR, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"2 · Биомы"));
            SendDlgItemMessageW(hwnd, IDC_GENERATOR, CB_SETCURSEL, w.generatorVersion-1, 0);
            SetDlgItemInt(hwnd, IDC_SEED, w.seed, FALSE);
            SetDlgItemInt(hwnd, IDC_MIN_Y, w.minY, TRUE);
            SetDlgItemInt(hwnd, IDC_MAX_Y, w.maxY, TRUE);
            SetDlgItemInt(hwnd, IDC_SEA_LEVEL, w.seaLevel, TRUE);
            SetDlgItemInt(hwnd, IDC_NOISE_STEP, w.noiseStep, TRUE);
            SetDlgItemInt(hwnd, IDC_AMPLITUDE, w.amplitude, TRUE);
            SetDlgItemInt(hwnd, IDC_RADIUS_XZ, config.view.radiusXZ, TRUE);
            SetDlgItemInt(hwnd, IDC_RADIUS_Y, config.view.radiusY, TRUE);
            return TRUE;
        }
        if (msg != WM_COMMAND) return FALSE;
        try {
            switch (LOWORD(wParam)) {
            case IDC_RANDOM_SEED:
                SetDlgItemInt(hwnd, IDC_SEED, Voxels::RandomSeed(), FALSE);
                SetDlgItemTextW(hwnd, IDC_STATUS, L"");
                return TRUE;
            case IDC_COPY_SEED:
                (void)Voxels::ParseSeed(Field(hwnd, IDC_SEED));
                SetFocus(GetDlgItem(hwnd, IDC_SEED));
                SendDlgItemMessageW(hwnd, IDC_SEED, EM_SETSEL, 0, -1);
                SendDlgItemMessageW(hwnd, IDC_SEED, WM_COPY, 0, 0);
                return TRUE;
            case IDOK: {
                auto& current = *reinterpret_cast<Voxels::WorldConfig*>(GetWindowLongPtrW(hwnd, DWLP_USER));
                auto next = current;
                next.world.generatorVersion = static_cast<unsigned>(
                    SendDlgItemMessageW(hwnd, IDC_GENERATOR, CB_GETCURSEL, 0, 0) + 1);
                next.world.seed = Voxels::ParseSeed(Field(hwnd, IDC_SEED));
                next.world.minY = Number(hwnd, IDC_MIN_Y);
                next.world.maxY = Number(hwnd, IDC_MAX_Y);
                next.world.seaLevel = Number(hwnd, IDC_SEA_LEVEL);
                next.world.noiseStep = Number(hwnd, IDC_NOISE_STEP);
                next.world.amplitude = Number(hwnd, IDC_AMPLITUDE);
                next.view.radiusXZ = Number(hwnd, IDC_RADIUS_XZ);
                next.view.radiusY = Number(hwnd, IDC_RADIUS_Y);
                next.Validate();
                current = next;
                EndDialog(hwnd, IDOK);
                return TRUE;
            }
            case IDCANCEL:
                EndDialog(hwnd, IDCANCEL);
                return TRUE;
            }
        } catch (const std::exception& error) {
            SetDlgItemTextA(hwnd, IDC_STATUS, error.what());
            return TRUE;
        }
        return FALSE;
    }
}

bool Common::EditWorldConfig(HWND owner, Voxels::WorldConfig& config) {
    const auto result = DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_WORLD),
                                        owner, WorldProc, reinterpret_cast<LPARAM>(&config));
    if (result == -1) MessageBoxW(owner, L"Cannot open the world settings.", L"MGPU-Voxels", MB_ICONERROR);
    return result == IDOK;
}

Voxels::BlockType Common::ChooseBlock(HWND owner, Voxels::BlockType selected) {
    using namespace Voxels;
    const auto menu = CreatePopupMenu();
    if (!menu) return selected;
    static const auto tiles = BuildTiles(false);
    std::array<HBITMAP, PlaceableBlocks.size()> icons{};
    for (unsigned i = 0; i < PlaceableBlocks.size(); ++i) {
        const auto id = PlaceableBlocks[i];
        const auto& block = Definition(id);
        const auto label = (i < 9 ? L"&" + std::to_wstring(i+1) + L"    " : std::wstring{}) + block.name;
        AppendMenuW(menu, MF_STRING | (id == selected ? MF_CHECKED : MF_UNCHECKED), i+1, label.c_str());

        // DIB rows are top-down, in BGRA order. Keep the bitmaps until the menu closes.
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = TileSide;
        info.bmiHeader.biHeight = -static_cast<LONG>(TileSide);
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        void* pixels = nullptr;
        icons[i] = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
        if (!icons[i]) continue;
        const auto& tile = tiles[TextureLayer(id, 1)];
        for (unsigned j = 0; j < tile.size(); ++j) {
            const auto& p = tile[j];
            static_cast<Texel*>(pixels)[j] = {p[2], p[1], p[0], p[3]};
        }
        MENUITEMINFOW item{sizeof(MENUITEMINFOW)};
        item.fMask = MIIM_BITMAP;
        item.hbmpItem = icons[i];
        SetMenuItemInfoW(menu, i+1, FALSE, &item);
    }
    POINT p{};
    GetCursorPos(&p);
    const UINT choice = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY, p.x, p.y, 0, owner, nullptr);
    DestroyMenu(menu);
    for (const auto bitmap : icons) if (bitmap) DeleteObject(bitmap);
    return choice && choice <= PlaceableBlocks.size() ? PlaceableBlocks[choice-1] : selected;
}
