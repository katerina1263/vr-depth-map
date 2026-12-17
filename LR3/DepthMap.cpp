// ЛР 3. Вариант 1. Конвертация карты глубины в ASCII STL
#define NOMINMAX
#include <windows.h>
#include <gl/GL.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <vector>
#include <stdexcept>
using namespace std;
namespace fs = std::filesystem;

struct Point {
    double x, y, z;
};

struct Face {
    int a, b, c;
    Point normal;
};

int height, width, countZ = 0;
double lowZ, highZ, cx, cy, span;
vector<Point> points;
vector<Face> faces;
fs::path source, output;
int mode = 1;
double tilt = -42, turn = -16, zoom = 1;
HDC dc;
GLuint font;
POINT mouse;

// В заголовке высота и ширина также записаны как double.
void readMap() {
    ifstream in(source, ios::binary | ios::ate);
    if (!in) throw runtime_error("Не удалось открыть карту.");
    auto bytes = in.tellg();
    in.seekg(0);
    double h, w;
    in.read((char*)&h, 8);
    in.read((char*)&w, 8);
    if (!in || !(h >= 2 && h <= 100000 && h == floor(h))
            || !(w >= 2 && w <= 100000 && w == floor(w))
            || h*w > 5000000 || bytes != streamoff(16 + 8*h*w))
        throw runtime_error("Неверные размеры или длина файла.");

    height = int(h);
    width = int(w);
    int left = width, right = 0, top = height, bottom = 0;
    for (int i = 0; i < height; ++i) {
        for (int j = 0; j < width; ++j) {
            double z;
            if (!in.read((char*)&z, 8) || !isfinite(z))
                throw runtime_error("Ошибка чтения глубины.");
            points.push_back({double(j), double(height-1-i), z});
            if (z == 0) continue;
            if (countZ == 0) lowZ = highZ = z;
            ++countZ;
            lowZ = min(lowZ, z);
            highZ = max(highZ, z);
            left = min(left, j);
            right = max(right, j);
            top = min(top, i);
            bottom = max(bottom, i);
        }
    }
    cx = (left + right) / 2.0;
    cy = height - 1 - (top + bottom) / 2.0;
    span = max(double(max(right-left, bottom-top)), highZ-lowZ);
}

// Порядок обхода даёт положительную Z-компоненту нормали.
void addFace(int a, int b, int c) {
    Point p = points[a], q = points[b], r = points[c];
    Point u{q.x-p.x, q.y-p.y, q.z-p.z};
    Point v{r.x-p.x, r.y-p.y, r.z-p.z};
    Point n{u.y*v.z-u.z*v.y, u.z*v.x-u.x*v.z, u.x*v.y-u.y*v.x};
    double len = sqrt(n.x*n.x + n.y*n.y + n.z*n.z);
    faces.push_back({a, b, c, {n.x/len, n.y/len, n.z/len}});
}

void buildMesh() {
    for (int i = 0; i < height-1; ++i) {
        for (int j = 0; j < width-1; ++j) {
            int a = i*width + j;
            int k = 0, ids[4];
            // Обходим углы ячейки против часовой стрелки.
            for (int id : {a, a+width, a+width+1, a+1})
                if (points[id].z != 0) ids[k++] = id;
            if (k >= 3) addFace(ids[0], ids[1], ids[2]);
            if (k == 4) addFace(ids[0], ids[2], ids[3]);
        }
    }
    if (faces.empty()) throw runtime_error("Нет поверхности.");
}

// Экспортируем именно ту сетку, которую показывает OpenGL.
void writeSTL() {
    ofstream out(output);
    out.imbue(locale::classic());
    out << setprecision(12) << "solid depthmap\n";
    for (const Face& f : faces) {
        Point n = f.normal;
        out << "  facet normal " << n.x << ' ' << n.y << ' '
            << n.z << "\n    outer loop\n";
        for (int id : {f.a, f.b, f.c}) {
            Point p = points[id];
            out << "      vertex " << p.x << ' ' << p.y
                << ' ' << p.z << '\n';
        }
        out << "    endloop\n  endfacet\n";
    }
    out << "endsolid depthmap\n";
    out.close();
    if (!out) throw runtime_error("Ошибка записи STL.");
}

void initGL(HWND window) {
    dc = GetDC(window);
    PIXELFORMATDESCRIPTOR fmt{};
    fmt.nSize = sizeof(fmt);
    fmt.nVersion = 1;
    fmt.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL
                | PFD_DOUBLEBUFFER;
    fmt.iPixelType = PFD_TYPE_RGBA;
    fmt.cColorBits = 32;
    fmt.cDepthBits = 24;
    int index = ChoosePixelFormat(dc, &fmt);
    if (!index || !SetPixelFormat(dc, index, &fmt)
        || !wglMakeCurrent(dc, wglCreateContext(dc)))
        throw runtime_error("Ошибка инициализации OpenGL.");
    HFONT h = CreateFontW(-20, 0, 0, 0, FW_MEDIUM, 0, 0, 0,
        DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, L"Segoe UI");
    auto old = SelectObject(dc, h);
    font = glGenLists(1120);
    wglUseFontBitmapsW(dc, 32, 96, font+32);
    wglUseFontBitmapsW(dc, 1024, 96, font+1024);
    SelectObject(dc, old);
    DeleteObject(h);
}

void textAt(int x, int y, const wstring& s) {
    glRasterPos2i(x, y);
    glListBase(font);
    glCallLists(GLsizei(s.size()), GL_UNSIGNED_SHORT, s.data());
}

// Цвет кодирует глубину, яркость зависит от наклона грани.
void draw(HWND window, bool swap = true) {
    RECT area;
    GetClientRect(window, &area);
    int w = area.right, h = area.bottom;
    if (w < 100 || h < 140) return;
    glClearColor(.055f, .09f, .145f, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    int side = min(w-304, h-66);
    double scale = side * .82 * zoom / span;
    glViewport(0, 0, w, h);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, w, 0, h, -50000, 50000);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glTranslated((w-286)/2., (h-48)/2., 0);
    glScaled(scale, scale, scale);
    glRotated(tilt, 1, 0, 0);
    glRotated(turn, 0, 0, 1);
    glTranslated(-cx, -cy, -(lowZ+highZ)/2);
    glEnable(GL_DEPTH_TEST);
    if (mode == 3) glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);
    glBegin(GL_TRIANGLES);
    for (const Face& f : faces) {
        Point n = f.normal;
        double l = .55 + .45*(-.5*n.x + .6*n.y + .62*n.z);
        for (int id : {f.a, f.b, f.c}) {
            Point p = points[id];
            double t = (p.z-lowZ) / max(1e-12, highZ-lowZ);
            if (mode == 2) glColor3d(l, l, l);
            else glColor3d((.14+.72*t*t)*l, (.47+.52*t)*l,
                           (.86-.38*t*t)*l);
            glVertex3d(p.x, p.y, p.z);
        }
    }
    glEnd();
    glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
    glDisable(GL_DEPTH_TEST);
    glLoadIdentity();
    glColor3f(.09f, .14f, .205f);
    int x = w-276;
    glRecti(x, 0, w, h);
    glRecti(0, h-58, w, h);
    glColor3f(.36f, .90f, .84f);
    textAt(24, h-36, L"OpenGL    /    Карта глубины");
    textAt(x+22, h-36, L"STL   /   ASCII");
    glColor3f(.94f, .96f, 1);
    textAt(320, h-36, source.filename().wstring());
    x += 22;
    wostringstream z;
    z << fixed << setprecision(3) << lowZ << L" ... " << highZ;
    textAt(x, h-105, L"Размеры   (Ш x В)");
    textAt(x, h-135, to_wstring(width)+L" x "+to_wstring(height));
    textAt(x, h-193, L"Ненулевые точки");
    textAt(x, h-223, to_wstring(countZ));
    textAt(x, h-281, L"Треугольники");
    textAt(x, h-311, to_wstring(faces.size()));
    textAt(x, h-369, L"Диапазон глубины");
    textAt(x, h-399, z.str());
    glColor3f(.36f, .90f, .84f);
    textAt(x, h-463, L"Файл записан");
    textAt(x, h-493, output.filename().wstring());
    glColor3f(.77f, .83f, .91f);
    textAt(x, 118, L"1   Глубина    2   Свет");
    textAt(x, 86, L"3   Сетка        R   Сброс");
    textAt(x, 54, L"Мышь   /   Вращение");
    textAt(x, 22, L"Колесо   /   Масштаб");
    if (swap) SwapBuffers(dc);
}

// Снимок клиентской области программы из буфера OpenGL.
void capture(HWND window, const fs::path& file) {
    RECT r;
    GetClientRect(window, &r);
    int w = r.right, h = r.bottom;
    vector<char> rgb(w*h*3);
    glReadBuffer(GL_BACK);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, w, h, GL_RGB, GL_UNSIGNED_BYTE, rgb.data());
    ofstream out(file, ios::binary);
    out << "P6\n" << w << " " << h << "\n255\n";
    for (int i = h-1; i >= 0; --i)
        out.write(rgb.data()+i*w*3, w*3);
    if (!out) throw runtime_error("Ошибка записи снимка.");
}

LRESULT CALLBACK events(HWND win, UINT msg, WPARAM k, LPARAM pos) {
    POINT p{short(LOWORD(pos)), short(HIWORD(pos))};
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(win, &ps);
        if (dc) draw(win);
        EndPaint(win, &ps);
        return 0;
    }
    case WM_LBUTTONDOWN:
        SetCapture(win);
        mouse = p;
        return 0;
    case WM_LBUTTONUP:
        ReleaseCapture();
        return 0;
    case WM_MOUSEMOVE:
        if (!(k & MK_LBUTTON)) return 0;
        turn += (p.x-mouse.x)*.5;
        tilt += (p.y-mouse.y)*.5;
        mouse = p;
        break;
    case WM_MOUSEWHEEL:
        zoom = clamp(zoom*pow(1.15, short(HIWORD(k))/120.), .2, 20.);
        break;
    case WM_KEYDOWN:
        if (k >= '1' && k <= '3') mode = int(k-'0');
        if (k == 'R') {
            tilt = -42;
            turn = -16;
            zoom = 1;
            mode = 1;
        }
        if (k == VK_ESCAPE) PostQuitMessage(0);
        break;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(win, msg, k, pos);
    }
    InvalidateRect(win, nullptr, FALSE);
    return 0;
}

int wmain(int argc, wchar_t** argv) {
    try {
        fs::path dir = fs::absolute(argv[0]).parent_path();
        source = argc > 1 ? fs::path(argv[1]) : dir/L"DepthMap_1.dat";
        if (source.extension() != L".dat" &&
            source.extension() != L".DAT")
            throw runtime_error("Ожидается файл DAT.");
        output = source;
        output.replace_extension(L".stl");
        readMap();
        buildMesh();
        writeSTL();
        WNDCLASSW wc{};
        wc.style = CS_OWNDC | CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = events;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = L"DepthWindow";
        RegisterClassW(&wc);
        DWORD style = WS_OVERLAPPEDWINDOW & ~WS_THICKFRAME;
        style &= ~WS_MAXIMIZEBOX;
        RECT r{0, 0, 1100, 702};
        AdjustWindowRect(&r, style, FALSE);
        HWND win = CreateWindowW(wc.lpszClassName,
            L"Карта глубины   /   OpenGL", style, 80, 36,
            r.right-r.left, r.bottom-r.top, nullptr, nullptr,
            wc.hInstance, nullptr);
        if (!win) throw runtime_error("Ошибка создания окна.");
        initGL(win);
        ShowWindow(win, SW_SHOW);
        UpdateWindow(win);
        if (argc == 3) {
            fs::path folder = argv[2];
            fs::create_directories(folder);
            for (int i = 1; i <= 3; ++i) {
                mode = i;
                if (i == 2) tilt = -62;
                if (i == 3) zoom = 12;
                draw(win, false);
                auto name = source.stem().wstring() + L"_"
                          + to_wstring(i) + L".ppm";
                capture(win, folder/name);
                SwapBuffers(dc);
            }
        } else {
            MSG msg;
            while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        }
        auto rc = wglGetCurrentContext();
        wglMakeCurrent(nullptr, nullptr);
        wglDeleteContext(rc);
        ReleaseDC(win, dc);
        DestroyWindow(win);
    } catch (const exception& e) {
        SetConsoleOutputCP(CP_UTF8);
        if (argc == 3) {
            fprintf(stderr, "%s\n", e.what());
        } else {
            wchar_t message[512]{};
            MultiByteToWideChar(CP_UTF8, 0, e.what(), -1, message, 512);
            MessageBoxW(nullptr, message, L"DepthMap", MB_ICONERROR);
        }
        return 1;
    }
    return 0;
}
