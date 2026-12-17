// ЛР4. Формирование изображения трёхмерной поверхности
#define NOMINMAX
#include <windows.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Data.Json.h>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <vector>
#include <stdexcept>
using namespace std;
namespace fs = std::filesystem;
using winrt::Windows::Data::Json::JsonObject;

struct Vec {
    double x, y, z;
};
struct Face {
    int a, b, c;
};
struct Config {
    fs::path dat, mesh, bmp;
    string format, model;
    Vec color, light, view;
    double power, ambient, kd, ks, gloss, rough, f0;
    int w, h;
};
Config cfg;
vector<Vec> points, normals;
vector<Face> faces;
constexpr double pi = 3.141592653589793;

Vec add(Vec a, Vec b) {
    return {a.x+b.x, a.y+b.y, a.z+b.z};
}
Vec sub(Vec a, Vec b) {
    return {a.x-b.x, a.y-b.y, a.z-b.z};
}
Vec mul(Vec a, double s) {
    return {a.x*s, a.y*s, a.z*s};
}
double dot(Vec a, Vec b) {
    return a.x*b.x + a.y*b.y + a.z*b.z;
}
Vec cross(Vec a, Vec b) {
    return {a.y*b.z-a.z*b.y, a.z*b.x-a.x*b.z, a.x*b.y-a.y*b.x};
}
Vec unit(Vec a) {
    double len = sqrt(dot(a,a));
    if (len < 1e-12) throw runtime_error("Нулевой вектор.");
    return mul(a, 1/len);
}

Vec triple(JsonObject obj, const wchar_t* name) {
    auto t = obj.GetNamedArray(name);
    if (t.Size()!=3) throw runtime_error("Ожидаются 3 числа.");
    return {t.GetNumberAt(0), t.GetNumberAt(1), t.GetNumberAt(2)};
}

void readConfig(fs::path file) {
    ifstream in(file, ios::binary);
    if (!in) throw runtime_error("Не найден файл JSON.");
    string s((istreambuf_iterator<char>(in)), {});
    if (s.substr(0,3)=="\xef\xbb\xbf") s.erase(0,3);
    auto root = JsonObject::Parse(winrt::to_hstring(s));
    auto input = root.GetNamedObject(L"input");
    auto out = root.GetNamedObject(L"output");
    auto mat = root.GetNamedObject(L"reflection_model");
    auto lamp = root.GetNamedObject(L"light");
    auto cam = root.GetNamedObject(L"camera");
    auto dir = file.parent_path();
    cfg.dat = dir / input.GetNamedString(L"file_name").c_str();
    cfg.mesh = dir / out.GetNamedString(L"file_name").c_str();
    cfg.bmp = dir / out.GetNamedString(L"image").c_str();
    cfg.format = winrt::to_string(out.GetNamedString(L"format"));
    cfg.model = winrt::to_string(mat.GetNamedString(L"name"));
    auto f = cfg.format, m = cfg.model;
    if ((f!="stl" && f!="obj" && f!="ply") ||
        cfg.mesh.extension()!="."+f || cfg.bmp.extension()!=".bmp"
        || cfg.dat.extension()!=".dat")
        throw runtime_error("Проверьте форматы и расширения.");
    if (m!="lambert" && m!="phong" && m!="cook_torrance")
        throw runtime_error("Неизвестная модель отражения.");
    double w = out.GetNamedNumber(L"width");
    double h = out.GetNamedNumber(L"height");
    if (w<64 || h<64 || w>4096 || h>4096 ||
        w!=floor(w) || h!=floor(h))
        throw runtime_error("Неверные размеры BMP.");
    cfg.w = int(w);
    cfg.h = int(h);
    cfg.light = unit(triple(lamp,L"direction"));
    cfg.power = lamp.GetNamedNumber(L"intensity");
    cfg.view = unit(sub(triple(cam,L"position"),
                        triple(cam,L"target")));
    cfg.color = triple(mat,L"color");
    cfg.ambient = mat.GetNamedNumber(L"ambient");
    cfg.kd = mat.GetNamedNumber(L"kd");
    cfg.ks = mat.GetNamedNumber(L"ks", 0.5);
    cfg.gloss = mat.GetNamedNumber(L"shininess", 32);
    cfg.rough = mat.GetNamedNumber(L"roughness", 0.35);
    cfg.f0 = mat.GetNamedNumber(L"f0", 0.04);
    if (cfg.power<0 || cfg.rough<0.03 || cfg.rough>1 ||
        cfg.gloss<=0 || cfg.f0<0 || cfg.f0>1)
        throw runtime_error("Недопустимые параметры света.");
    for (double v : {cfg.kd, cfg.ks, cfg.ambient, cfg.color.x,
                     cfg.color.y, cfg.color.z})
        if (v<0 || v>1) throw runtime_error("Нужен диапазон 0..1.");
}

Vec faceNormal(Face f) {
    return cross(sub(points[f.b], points[f.a]),
                 sub(points[f.c], points[f.a]));
}

// Сохраняем индекс ненулевой точки в исходной сетке.
void readMap() {
    ifstream in(cfg.dat, ios::binary | ios::ate);
    if (!in) throw runtime_error("Не найден DAT.");
    auto size = in.tellg();
    in.seekg(0);
    double rows, cols;
    in.read((char*)&rows,8);
    in.read((char*)&cols,8);
    if (!in || !(rows>=2 && cols>=2 && rows*cols<=5000000)
        || rows!=floor(rows) || cols!=floor(cols)
        || size!=streamoff(16+8*rows*cols))
        throw runtime_error("Ошибка размера DAT.");
    int h = int(rows), w = int(cols);
    vector<int> grid(w*h,-1);
    for (int i=0; i<h; ++i) {
        for (int j=0; j<w; ++j) {
            double z;
            if (!in.read((char*)&z,8) || !isfinite(z))
                throw runtime_error("Ошибка глубины.");
            if (!z) continue;
            grid[i*w+j] = int(points.size());
            points.push_back({double(j),double(h-1-i),z});
        }
    }
    for (int i=0; i<h-1; ++i) {
        for (int j=0; j<w-1; ++j) {
            int a=i*w+j, id[4], k=0;
            for (int t : {a,a+w,a+w+1,a+1})
                if (grid[t]>=0) id[k++]=grid[t];
            if (k>=3) faces.push_back({id[0],id[1],id[2]});
            if (k==4) faces.push_back({id[0],id[2],id[3]});
        }
    }
    if (faces.empty()) throw runtime_error("Нет треугольников.");
    normals.resize(points.size());
    for (Face f : faces) {
        Vec n = faceNormal(f);
        for (int v : {f.a,f.b,f.c}) normals[v]=add(normals[v],n);
    }
    for (Vec& n : normals)
        if (dot(n,n)>0) n=unit(n);
    cout << w << " x " << h << " | " << points.size()
         << " vertices | " << faces.size() << " triangles\n";
}

void writeMesh() {
    fs::create_directories(cfg.mesh.parent_path());
    ofstream out(cfg.mesh);
    out << setprecision(12);
    if (cfg.format=="stl") {
        out << "solid depth\n";
        for (Face f : faces) {
            Vec n=unit(faceNormal(f));
            out << "facet normal " << n.x << ' ' << n.y
                << ' ' << n.z << "\nouter loop\n";
            for (int i : {f.a,f.b,f.c}) {
                Vec p=points[i];
                out << "vertex " << p.x << ' ' << p.y
                    << ' ' << p.z << '\n';
            }
            out << "endloop\nendfacet\n";
        }
        out << "endsolid depth\n";
    } else {
        bool ply = cfg.format=="ply";
        if (ply)
            out << "ply\nformat ascii 1.0\nelement vertex "
                << points.size() << "\nproperty double x\n"
                << "property double y\nproperty double z\n"
                << "element face " << faces.size()
                << "\nproperty list uchar int vertex_indices\n"
                << "end_header\n";
        for (Vec p : points)
            out << (ply ? "" : "v ") << p.x << ' ' << p.y
                << ' ' << p.z << '\n';
        int offset = ply ? 0 : 1;
        for (Face f : faces)
            out << (ply ? "3 " : "f ") << f.a+offset << ' '
                << f.b+offset << ' ' << f.c+offset << '\n';
    }
    out.close();
    if (!out) throw runtime_error("Ошибка сохранения сетки.");
}

// Микрогранная модель Кука — Торренса, распределение GGX.
double geometry(double cosine, double k) {
    return cosine/(cosine*(1-k)+k);
}

Vec shade(Vec n) {
    Vec l=cfg.light, v=cfg.view, white{1,1,1};
    Vec base=mul(cfg.color,cfg.ambient);
    double nl=dot(n,l), nv=dot(n,v);
    if (nl<=0 || nv<=0) return base;
    double diffuse=cfg.kd*nl/pi, spec=0;
    if (cfg.model=="phong") {
        Vec r=sub(mul(n,2*nl),l);
        spec=cfg.ks*pow(max(0.,dot(r,v)),cfg.gloss);
    } else if (cfg.model=="cook_torrance") {
        Vec h=unit(add(l,v));
        double nh=max(0.,dot(n,h));
        double a2=pow(cfg.rough,4);
        double b=nh*nh*(a2-1)+1;
        double d=a2/(pi*b*b);
        double k=pow(cfg.rough+1,2)/8;
        double g=geometry(nl,k)*geometry(nv,k);
        double f=cfg.f0+(1-cfg.f0)*pow(1-dot(v,h),5);
        spec=d*g*f/(4*nv);
        diffuse*=1-f;
    }
    Vec radiance=add(mul(cfg.color,diffuse),mul(white,spec));
    return add(base,mul(radiance,cfg.power));
}

// Ортографическая проекция с подбором масштаба по границам.
vector<Vec> project() {
    Vec v=cfg.view, up{0,1,0};
    if (abs(v.y)>0.999) up={0,0,1};
    Vec x=unit(cross(up,v)), y=cross(v,x);
    double left=1e30, right=-1e30, top=-1e30, bottom=1e30;
    vector<Vec> screen;
    for (Vec p : points) {
        Vec q{dot(p,x),dot(p,y),dot(p,v)};
        screen.push_back(q);
        left=min(left,q.x);
        right=max(right,q.x);
        bottom=min(bottom,q.y);
        top=max(top,q.y);
    }
    double scale=0.88*min(cfg.w/(right-left),cfg.h/(top-bottom));
    for (Vec& q : screen) {
        q.x=(q.x-(left+right)/2)*scale+cfg.w/2.;
        q.y=(q.y-(top+bottom)/2)*scale+cfg.h/2.;
    }
    return screen;
}

double edge(Vec a, Vec b, double x, double y) {
    return (b.x-a.x)*(y-a.y)-(b.y-a.y)*(x-a.x);
}

unsigned char channel(double c) {
    return (unsigned char)round(255*pow(clamp(c,0.,1.),1/2.2));
}

void render() {
    int w=cfg.w, h=cfg.h, stride=(w*3+3)/4*4;
    vector<double> depth(w*h,-1e30);
    vector<unsigned char> pixels(stride*h);
    for (int y=0; y<h; ++y) {
        for (int x=0; x<w; ++x) {
            int k=y*stride+3*x;
            pixels[k]=52;
            pixels[k+1]=35;
            pixels[k+2]=22;
        }
    }
    auto q=project();
    for (Face t : faces) {
        Vec a=q[t.a], b=q[t.b], c=q[t.c];
        double area=edge(a,b,c.x,c.y);
        if (abs(area)<1e-12) continue;
        int x0=max(0,int(min({a.x,b.x,c.x})));
        int x1=min(w-1,int(max({a.x,b.x,c.x})));
        int y0=max(0,int(min({a.y,b.y,c.y})));
        int y1=min(h-1,int(max({a.y,b.y,c.y})));
        for (int y=y0; y<=y1; ++y) {
            for (int x=x0; x<=x1; ++x) {
                double u=edge(b,c,x+.5,y+.5)/area;
                double v=edge(c,a,x+.5,y+.5)/area;
                double s=1-u-v;
                if (min({u,v,s}) < -1e-9) continue;
                double z=u*a.z+v*b.z+s*c.z;
                if (z<=depth[y*w+x]) continue;
                depth[y*w+x]=z;
                Vec n=add(mul(normals[t.a],u),
                          mul(normals[t.b],v));
                n=unit(add(n,mul(normals[t.c],s)));
                Vec rgb=shade(n);
                int k=y*stride+3*x;
                pixels[k]=channel(rgb.z);
                pixels[k+1]=channel(rgb.y);
                pixels[k+2]=channel(rgb.x);
            }
        }
    }
    // BMP хранит строки снизу вверх в порядке BGR.
    BITMAPFILEHEADER file{};
    BITMAPINFOHEADER info{};
    file.bfType=0x4D42;
    file.bfOffBits=sizeof(file)+sizeof(info);
    file.bfSize=file.bfOffBits+stride*h;
    info.biSize=sizeof(info);
    info.biWidth=w;
    info.biHeight=h;
    info.biPlanes=1;
    info.biBitCount=24;
    info.biSizeImage=stride*h;
    fs::create_directories(cfg.bmp.parent_path());
    ofstream out(cfg.bmp,ios::binary);
    out.write((char*)&file,sizeof(file));
    out.write((char*)&info,sizeof(info));
    out.write((char*)pixels.data(),pixels.size());
    out.close();
    if (!out) throw runtime_error("Ошибка записи BMP.");
}

int wmain(int argc, wchar_t** argv) {
    SetConsoleOutputCP(CP_UTF8);
    try {
        winrt::init_apartment();
        auto dir=fs::absolute(argv[0]).parent_path();
        auto path=argc>1 ? fs::absolute(argv[1]) : dir/"config.json";
        readConfig(path);
        readMap();
        writeMesh();
        render();
        cout << cfg.model << " | " << cfg.mesh.u8string()
             << " | " << cfg.bmp.u8string() << '\n';
        return 0;
    } catch (const winrt::hresult_error& e) {
        cerr << "JSON / WinRT: " << winrt::to_string(e.message());
    } catch (const exception& e) {
        cerr << e.what();
    }
    cerr << '\n';
    return 1;
}
