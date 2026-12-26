// Build-time ICO writer. The app and the tray use the same two-reel mark.
// Supersample a small analytic drawing so the 16 px and 2x sizes stay crisp.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <string_view>

// The installer uses the same inks as the desktop guide. Draw at 4x for
// high-DPI monitors, with no binary artwork checked into the source tree.
bool wizardArt(bool small) {
    const int w = small ? 220 : 656, h = small ? 220 : 1256;
    std::ofstream out(small ? "mark.bmp" : "setup.bmp",std::ios::binary);
    auto put = [&](int value, int size = 4) {
        for (int i=0; i<size; ++i) out.put(char(value>>(8*i)));
    };
    put(0x4d42,2); put(54+w*h*3); put(0); put(54);
    put(40); put(w); put(h); put(1,2); put(24,2); put(0); put(w*h*3);
    put(0); put(0); put(0); put(0);
    constexpr int navy=0x172239, orange=0xff8058, paper=0xfaf9f5, mint=0x80e3bf;
    constexpr std::array bars{1,3,5,4,7,10,5,6,11,16,12,6,8,14,20,13,7,5,9,15,11,5,6,4,3,2,1};
    for (int row=h-1; row>=0; --row) for (int col=0; col<w; ++col) {
        double x=(col+.5)/4, y=(row+.5)/4;
        double dx=std::abs(x-(small ? 27.5 : 82.));
        double dy=y-(small ? 27.5 : 76.);
        double radius=small ? 8.3 : 17.5;
        auto reel=std::hypot(dx-1.35*radius,dy)/radius;
        int c=small ? 0xffffff : navy;
        if (reel<1.31 && reel>.68) c=x>w/8. ? orange : small ? navy : paper;
        if (dx<1.36*radius && dy>.68*radius && dy<1.31*radius) c=small ? navy : paper;
        if (!small) {
            int bar = int(std::round((x-17)/5));
            if (bar>=0 && bar<int(bars.size()) && std::abs(x-17-5*bar)<1.25 && std::abs(y-149)<bars[bar])
                c=bar==14 ? orange : mint;
            if ((dx<.85 && y>178 && y<=193) || (dx<=32 && std::abs(y-193)<.85) ||
                (std::abs(dx-32)<.85 && y>193 && y<=210)) c=0x8194b5;
            double a=std::abs(dx-32);
            double edge=std::hypot(std::max(0.,a-17),std::max(0.,std::abs(y-242)-27));
            if (edge<=6) c=edge>4 ? paper : 0x202e49;
            auto driver=std::hypot(a,y-253);
            if (std::abs(std::hypot(a,y-225)-5)<1 || std::abs(driver-13)<1) c=paper;
            if (driver<5) c=orange;
        }
        put(c,3);
    }
    return out.good();
}

int main(int argc, char** argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--installer" && (!wizardArt(true) || !wizardArt(false)))
        return 1;
    std::ofstream file("nouva.ico", std::ios::binary);
    auto byte = [&](int v) { file.put(char(v)); };
    auto word = [&](int v) { byte(v); byte(v >> 8); };
    auto dword = [&](int v) { word(v); word(v >> 16); };
    constexpr std::array sizes{16, 20, 24, 32, 40, 48, 64, 128};
    word(0); word(1); word(int(sizes.size()));
    int offset = int(6 + sizes.size() * 16);
    for (int n : sizes) {
        int count = 40 + n * n * 4 + ((n + 31) / 32) * 4 * n;
        byte(n); byte(n); word(0); word(1); word(32); dword(count); dword(offset);
        offset += count;
    }
    for (int n : sizes) {
        dword(40); dword(n); dword(2 * n); word(1); word(32); dword(0); dword(n * n * 4);
        dword(0); dword(0); dword(0); dword(0);
        for (int y = n - 1; y >= 0; --y) for (int x = 0; x < n; ++x) {
            int red = 0, green = 0, blue = 0, alpha = 0;
            for (int sy = 0; sy < 6; ++sy) for (int sx = 0; sx < 6; ++sx) {
                double px = (x + (sx + .5) / 6) / n, py = (y + (sy + .5) / 6) / n;
                auto dx = std::abs(px - .5), dy = std::abs(py - .5);
                if (std::hypot(std::max(0., dx - .272), std::max(0., dy - .272)) > .218) continue;
                auto r = std::hypot(dx - .193, py - .471);
                int color = 0x172239;
                if ((r > .078 && r < .181) || (dx <= .197 && py > .607 && py < .677))
                    color = px > .51 && r < .181 ? 0xff7b52 : 0xfff7e5;
                red += color >> 16;
                green += (color >> 8) & 255;
                blue += color & 255;
                ++alpha;
            }
            auto div = std::max(1, alpha);
            byte(blue / div); byte(green / div); byte(red / div); byte(alpha * 255 / 36);
        }
        for (int i = 0; i < (n + 31) / 32 * n; ++i) dword(0);
    }
    return file.good() ? 0 : 1;
}
