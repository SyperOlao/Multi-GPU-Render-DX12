#include "WorldDialog.h"
#include "WorldDialogIds.h"
#include <commctrl.h>
#include <algorithm>
#include <charconv>
#include <stdexcept>
#include <string>

namespace {
    struct WorldDialog {
        Voxels::WorldConfig config;
        bool streaming;
    };

    void ShowDistance(HWND hwnd, const Voxels::ViewSettings& view) {
        const auto horizontal = L"По X и Z   " + std::to_wstring(view.radiusXZ) +
                                L" из " + std::to_wstring(view.MaxRadiusXZ) + L"    [− / +]";
        const auto vertical = L"По Y   " + std::to_wstring(view.radiusY) +
                              L" из " + std::to_wstring(view.MaxRadiusY);
        const auto side = std::to_wstring(2*view.radiusXZ + 1);
        const int count = view.WindowSize(view.radiusXZ, view.radiusY);
        const auto size = side + L" × " + side + L" × " + std::to_wstring(2*view.radiusY + 1) +
                          L"    ·    до " + std::to_wstring(count) +
                          (count % 10 == 1 && count % 100 != 11 ? L" чанка" : L" чанков");
        SetDlgItemTextW(hwnd, IDC_RADIUS_XZ_TEXT, horizontal.c_str());
        SetDlgItemTextW(hwnd, IDC_RADIUS_Y_TEXT, vertical.c_str());
        SetDlgItemTextW(hwnd, IDC_WINDOW_SIZE, size.c_str());
    }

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

    void EnableCaveFields(HWND hwnd) {
        const auto version = SendDlgItemMessageW(hwnd, IDC_GENERATOR, CB_GETCURSEL, 0, 0) + 1;
        for (int id : {IDC_CAVE_DEPTH, IDC_TUNNEL_WIDTH, IDC_ENTRANCE_PERCENT})
            EnableWindow(GetDlgItem(hwnd, id), version >= Voxels::WorldSettings::CaveVersion);
    }

    INT_PTR CALLBACK WorldProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        if (msg == WM_INITDIALOG) {
            SetWindowLongPtrW(hwnd, DWLP_USER, lParam);
            const auto& dialog = *reinterpret_cast<const WorldDialog*>(lParam);
            const auto& config = dialog.config;
            const auto& w = config.world;
            SetDlgItemInt(hwnd, IDC_SLOT, config.slot, FALSE);
            SendDlgItemMessageW(hwnd, IDC_GENERATOR, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"1 · Базовый"));
            SendDlgItemMessageW(hwnd, IDC_GENERATOR, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"2 · Биомы"));
            SendDlgItemMessageW(hwnd, IDC_GENERATOR, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"3 · Пещеры"));
            SendDlgItemMessageW(hwnd, IDC_GENERATOR, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"4 · Лес и руда"));
            SendDlgItemMessageW(hwnd, IDC_GENERATOR, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"5 · Водоёмы"));
            SendDlgItemMessageW(hwnd, IDC_GENERATOR, CB_SETCURSEL, w.generatorVersion-1, 0);
            SetDlgItemInt(hwnd, IDC_CAVE_DEPTH, w.caveDepth, FALSE);
            SetDlgItemInt(hwnd, IDC_TUNNEL_WIDTH, w.tunnelWidth, FALSE);
            SetDlgItemInt(hwnd, IDC_ENTRANCE_PERCENT, w.entrancePercent, FALSE);
            EnableCaveFields(hwnd);
            SetDlgItemInt(hwnd, IDC_SEED, w.seed, FALSE);
            SetDlgItemInt(hwnd, IDC_MIN_Y, w.minY, TRUE);
            SetDlgItemInt(hwnd, IDC_MAX_Y, w.maxY, TRUE);
            SetDlgItemInt(hwnd, IDC_SEA_LEVEL, w.seaLevel, TRUE);
            SetDlgItemInt(hwnd, IDC_NOISE_STEP, w.noiseStep, TRUE);
            SetDlgItemInt(hwnd, IDC_AMPLITUDE, w.amplitude, TRUE);
            SendDlgItemMessageW(hwnd, IDC_RADIUS_XZ, TBM_SETRANGEMAX, TRUE, config.view.MaxRadiusXZ);
            constexpr int tickStep = Voxels::ViewSettings::MaxRadiusXZ / 16;
            SendDlgItemMessageW(hwnd, IDC_RADIUS_XZ, TBM_SETTICFREQ, tickStep, 0);
            SendDlgItemMessageW(hwnd, IDC_RADIUS_XZ, TBM_SETPAGESIZE, 0, tickStep);
            SendDlgItemMessageW(hwnd, IDC_RADIUS_XZ, TBM_SETPOS, TRUE, config.view.radiusXZ);
            SendDlgItemMessageW(hwnd, IDC_RADIUS_Y, TBM_SETRANGEMAX, TRUE, config.view.MaxRadiusY);
            SendDlgItemMessageW(hwnd, IDC_RADIUS_Y, TBM_SETPOS, TRUE, config.view.radiusY);
            ShowDistance(hwnd, config.view);
            for (const auto label : {L"Авто · шаг 1, 2, 4", L"Полный · шаг 1", L"Шаг 1, 2"})
                SendDlgItemMessageW(hwnd, IDC_LOD, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label));
            SendDlgItemMessageW(hwnd, IDC_LOD, CB_SETCURSEL, config.view.lod, 0);
            CheckDlgButton(hwnd, IDC_STREAMING, dialog.streaming ? BST_CHECKED : BST_UNCHECKED);
            for (const auto label : Common::WeatherNames)
                SendDlgItemMessageW(hwnd, IDC_WEATHER, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label));
            const auto& weather = config.weather;
            SendDlgItemMessageW(hwnd, IDC_WEATHER, CB_SETCURSEL, static_cast<WPARAM>(weather.mode), 0);
            SetDlgItemInt(hwnd, IDC_INTENSITY, weather.intensity, FALSE);
            SetDlgItemInt(hwnd, IDC_WIND_SPEED, weather.windSpeed, FALSE);
            SetDlgItemInt(hwnd, IDC_WIND_ANGLE, weather.windAngle, FALSE);
            CheckDlgButton(hwnd, IDC_WATERFALLS, weather.waterfalls ? BST_CHECKED : BST_UNCHECKED);
            return TRUE;
        }
        auto* dialog = reinterpret_cast<WorldDialog*>(GetWindowLongPtrW(hwnd, DWLP_USER));
        if (!dialog) return FALSE;
        if (msg == WM_HSCROLL && lParam) {
            auto& view = dialog->config.view;
            const auto before = view;
            view.radiusY = static_cast<int>(SendDlgItemMessageW(hwnd, IDC_RADIUS_Y, TBM_GETPOS, 0, 0));
            view.radiusXZ = static_cast<int>(SendDlgItemMessageW(hwnd, IDC_RADIUS_XZ, TBM_GETPOS, 0, 0));
            if (!view.SameRadii(before)) {
                CheckDlgButton(hwnd, IDC_STREAMING, BST_CHECKED);
                ShowDistance(hwnd, view);
            }
            return TRUE;
        }
        if (msg != WM_COMMAND) return FALSE;
        try {
            switch (LOWORD(wParam)) {
            case IDC_GENERATOR:
                if (HIWORD(wParam) == CBN_SELCHANGE) EnableCaveFields(hwnd);
                return TRUE;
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
                auto next = dialog->config;
                next.slot = Number(hwnd, IDC_SLOT);
                next.view.lod = static_cast<int>(SendDlgItemMessageW(hwnd, IDC_LOD, CB_GETCURSEL, 0, 0));
                next.world.generatorVersion = static_cast<unsigned>(
                    SendDlgItemMessageW(hwnd, IDC_GENERATOR, CB_GETCURSEL, 0, 0) + 1);
                next.world.seed = Voxels::ParseSeed(Field(hwnd, IDC_SEED));
                next.world.minY = Number(hwnd, IDC_MIN_Y);
                next.world.maxY = Number(hwnd, IDC_MAX_Y);
                next.world.seaLevel = Number(hwnd, IDC_SEA_LEVEL);
                next.world.noiseStep = Number(hwnd, IDC_NOISE_STEP);
                next.world.amplitude = Number(hwnd, IDC_AMPLITUDE);
                if (next.world.HasCaves()) {
                    next.world.caveDepth = Number(hwnd, IDC_CAVE_DEPTH);
                    next.world.tunnelWidth = Number(hwnd, IDC_TUNNEL_WIDTH);
                    next.world.entrancePercent = Number(hwnd, IDC_ENTRANCE_PERCENT);
                }
                next.weather.mode = static_cast<Voxels::Precipitation>(
                    SendDlgItemMessageW(hwnd, IDC_WEATHER, CB_GETCURSEL, 0, 0));
                next.weather.intensity = Number(hwnd, IDC_INTENSITY);
                next.weather.windSpeed = Number(hwnd, IDC_WIND_SPEED);
                next.weather.windAngle = Number(hwnd, IDC_WIND_ANGLE);
                next.weather.waterfalls = IsDlgButtonChecked(hwnd, IDC_WATERFALLS) == BST_CHECKED;
                next.Validate();
                dialog->config = next;
                dialog->streaming = IsDlgButtonChecked(hwnd, IDC_STREAMING) == BST_CHECKED;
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

bool Common::EditWorldConfig(HWND owner, Voxels::WorldConfig& config, bool& streaming) {
    INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_BAR_CLASSES};
    InitCommonControlsEx(&controls);
    WorldDialog dialog{config, streaming};
    const auto result = DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_WORLD),
                                        owner, WorldProc, reinterpret_cast<LPARAM>(&dialog));
    if (result == -1) MessageBoxW(owner, L"Cannot open the world settings.", L"MGPU-Voxels", MB_ICONERROR);
    if (result != IDOK) return false;
    config = dialog.config;
    streaming = dialog.streaming;
    return true;
}

Voxels::BlockType Common::ChooseBlock(HWND owner, Voxels::BlockType selected, const Voxels::TileIcons& tiles) {
    using namespace Voxels;
    const auto menu = CreatePopupMenu();
    if (!menu) return selected;
    std::array<HBITMAP, PlaceableBlocks.size()> icons{};
    for (unsigned i = 0; i < PlaceableBlocks.size(); ++i) {
        const auto id = PlaceableBlocks[i];
        const auto& block = Definition(id);
        const auto label = (i < 9 ? L"&" + std::to_wstring(i+1) + L"    " : std::wstring{}) + block.name;
        AppendMenuW(menu, MF_STRING | (id == selected ? MF_CHECKED : MF_UNCHECKED), i+1, label.c_str());

        // DIB rows are top-down, in BGRA order. Keep the bitmaps until the menu closes.
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = IconSide;
        info.bmiHeader.biHeight = -static_cast<LONG>(IconSide);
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
