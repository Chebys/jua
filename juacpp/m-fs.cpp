#include "jua-value.h"
#include "jua-vm.h"
#include <filesystem>
#include <fstream>
#include <chrono>
#include <sstream>
#include <cstring>

using namespace Jua;
using std::string;
namespace fs = std::filesystem;

namespace {

// Jua 字符串是 UTF-8；std::filesystem 的窄字符接口在 Windows 上是本地编码，
// 所以统一转成 u8string 再构造 path。
fs::path toPath(const string& s){
    std::u8string u8(reinterpret_cast<const char8_t*>(s.data()), s.size());
    return fs::path(u8);
}

string fromPath(const fs::path& p){
    auto u8 = p.u8string();
    return string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

string argStr(const jualist& args, size_t i, const char* who){
    if(i >= args.size() || args[i]->type != Value::Str)
        throw new JuaTypeError(string(who) + ": argument " + std::to_string(i) + " must be a string");
    return static_cast<String*>(args[i])->value;
}

bool argBool(const jualist& args, size_t i, const char* who){
    if(i >= args.size()) return false;
    auto v = args[i];
    if(v->type == Value::Null) return false;
    if(v->type == Value::Bool) return v->toBoolean();
    throw new JuaTypeError(string(who) + ": option must be null or boolean");
}

void throwIO(const char* op, const string& path, const std::error_code& ec){
    throw new JuaError("fs: " + string(op) + " " + path + ": " + ec.message());
}

string typeName(const fs::file_status& st){
    if(fs::is_regular_file(st)) return "file";
    if(fs::is_directory(st)) return "directory";
    return "other";
}

// String 或 Buffer → 字节视图
std::pair<const char*, size_t> dataOf(Value* v, const char* who){
    if(v->type == Value::Str){
        auto s = static_cast<String*>(v);
        return {s->value.data(), s->value.size()};
    }
    if(v->isType(Buffer::type_id)){
        auto b = static_cast<Buffer*>(v);
        return {reinterpret_cast<const char*>(b->bytes), b->length};
    }
    throw new JuaTypeError(string(who) + ": data must be a string or buffer");
}

double mtimeMs(const fs::path& p, std::error_code& ec){
    auto ft = fs::last_write_time(p, ec);
    if(ec) return 0;
    auto sctp = std::chrono::clock_cast<std::chrono::system_clock>(ft);
    return (double)std::chrono::duration_cast<std::chrono::milliseconds>(
        sctp.time_since_epoch()).count();
}

// 只读（含 +）的模式用 seekg/tellg，只写的用 seekp/tellp
bool canRead(const string& mode){
    return mode.find('r') != string::npos || mode.find('+') != string::npos;
}

std::fstream* streamOf(File* f, const char* what){
    if(f->closed || !f->stream)
        throw new JuaError("fs: " + string(what) + " " + f->path + ": file is closed");
    return static_cast<std::fstream*>(f->stream);
}

// 把字节复制进新的 Buffer
Buffer* bufferOf(VM* vm, const string& s){
    auto buf = new Buffer(vm, s.size());
    if(!s.empty()) std::memcpy(buf->bytes, s.data(), s.size());
    return buf;
}

} // namespace

namespace Jua {

File::File(VM* vm_): Object(vm_, vm_->FileProto){}

File::~File(){
    if(stream){
        auto s = static_cast<std::fstream*>(stream);
        if(s->is_open()) s->close();
        delete s;
        stream = nullptr;
    }
}

File* asFile(Value* v){
    if(!v || !v->isType(File::type_id)) return nullptr;
    return static_cast<File*>(v);
}

Object* VM::makeFS(){
    auto fsmod = new Object(this);

    // 打开文件：fs.File 的构造与 fs.open 共用
    auto open = [this](const jualist& args) -> Value* {
        if(args.empty()) throw new JuaTypeError("fs.open() requires a path");
        string path = argStr(args, 0, "fs.open()");
        string mode = args.size() > 1 ? argStr(args, 1, "fs.open()") : "r";
        std::ios::openmode m;
        if(mode == "r")       m = std::ios::in | std::ios::binary;
        else if(mode == "w")  m = std::ios::out | std::ios::binary | std::ios::trunc;
        else if(mode == "a")  m = std::ios::out | std::ios::binary | std::ios::app;
        else if(mode == "r+") m = std::ios::in | std::ios::out | std::ios::binary;
        else if(mode == "w+") m = std::ios::in | std::ios::out | std::ios::binary | std::ios::trunc;
        else if(mode == "a+") m = std::ios::in | std::ios::out | std::ios::binary | std::ios::app;
        else throw new JuaTypeError("fs.open(): invalid mode '" + mode + "'");
        auto f = new File(this);
        auto stream = new std::fstream(toPath(path), m);
        if(!stream->is_open()){
            delete stream;
            throw new JuaError("fs: open " + path + ": cannot open");
        }
        f->stream = stream;
        f->path = path;
        f->mode = mode;
        f->setProp("path", new String(this, path));
        f->setProp("mode", new String(this, mode));
        f->setProp("closed", Boolean::getInst(false));
        return f;
    };

    auto fileCls = buildClass(open);
    FileProto = fileCls;

    // File.read 与 File.readAsBuffer 共用：返回读到的字节
    auto readBytes = [](File* f, const jualist& args, size_t idx) -> string {
        auto s = streamOf(f, "read");
        if(!canRead(f->mode))
            throw new JuaError("fs: read " + f->path + ": file is not open for reading");
        if(args.size() > idx){
            int64_t n = args[idx]->toInt();
            if(n < 0) throw new JuaRangeError("File.read(): length must not be negative");
            string buf((size_t)n, '\0');
            s->read(buf.data(), (std::streamsize)n);
            buf.resize((size_t)s->gcount());
            return buf;
        }
        std::ostringstream ss;
        ss << s->rdbuf();
        return ss.str();
    };

    fileCls->setProp("read", makeFunc([this, readBytes](jualist& args) -> Value* {
        auto f = asFile(args[0]);
        if(!f) throw new JuaTypeError("File.read(): self is not a file");
        return new String(this, readBytes(f, args, 1));
    }));
    fileCls->setProp("readAsBuffer", makeFunc([this, readBytes](jualist& args) -> Value* {
        auto f = asFile(args[0]);
        if(!f) throw new JuaTypeError("File.readAsBuffer(): self is not a file");
        return bufferOf(this, readBytes(f, args, 1));
    }));
    fileCls->setProp("write", makeFunc([this](jualist& args) -> Value* {
        auto f = asFile(args[0]);
        if(!f) throw new JuaTypeError("File.write(): self is not a file");
        auto s = streamOf(f, "write");
        if(f->mode == "r")
            throw new JuaError("fs: write " + f->path + ": file is not open for writing");
        auto [data, len] = dataOf(args.size() > 1 ? args[1] : nullptr, "File.write()");
        s->write(data, (std::streamsize)len);
        if(!*s) throw new JuaError("fs: write " + f->path + ": write failed");
        s->flush();
        return new Number(this, (double)len);
    }));
    fileCls->setProp("seek", makeFunc([this](jualist& args) -> Value* {
        auto f = asFile(args[0]);
        if(!f) throw new JuaTypeError("File.seek(): self is not a file");
        auto s = streamOf(f, "seek");
        if(args.size() < 2) throw new JuaTypeError("File.seek() requires an offset");
        int64_t off = args[1]->toInt();
        std::ios::seekdir way = std::ios::beg;
        if(args.size() > 2){
            string w = args[2]->toString();
            if(w == "set") way = std::ios::beg;
            else if(w == "cur") way = std::ios::cur;
            else if(w == "end") way = std::ios::end;
            else throw new JuaTypeError("File.seek(): whence must be set, cur or end");
        }
        s->clear();
        bool rd = canRead(f->mode);
        if(rd) s->seekg((std::streamoff)off, way);
        else s->seekp((std::streamoff)off, way);
        if(!*s) throw new JuaError("fs: seek " + f->path + ": seek failed");
        int64_t pos = rd ? (int64_t)s->tellg() : (int64_t)s->tellp();
        return new Number(this, (double)pos);
    }));
    fileCls->setProp("tell", makeFunc([this](jualist& args) -> Value* {
        auto f = asFile(args[0]);
        if(!f) throw new JuaTypeError("File.tell(): self is not a file");
        auto s = streamOf(f, "tell");
        int64_t pos = canRead(f->mode) ? (int64_t)s->tellg() : (int64_t)s->tellp();
        return new Number(this, (double)pos);
    }));
    fileCls->setProp("size", makeFunc([this](jualist& args) -> Value* {
        auto f = asFile(args[0]);
        if(!f) throw new JuaTypeError("File.size(): self is not a file");
        std::error_code ec;
        auto sz = fs::file_size(toPath(f->path), ec);
        if(ec) throwIO("size", f->path, ec);
        return new Number(this, (double)sz);
    }));
    fileCls->setProp("flush", makeFunc([](jualist& args) -> Value* {
        auto f = asFile(args[0]);
        if(!f) throw new JuaTypeError("File.flush(): self is not a file");
        streamOf(f, "flush")->flush();
        return Null::getInst();
    }));
    fileCls->setProp("close", makeFunc([this](jualist& args) -> Value* {
        auto f = asFile(args[0]);
        if(!f) throw new JuaTypeError("File.close(): self is not a file");
        if(!f->closed && f->stream){
            auto s = static_cast<std::fstream*>(f->stream);
            if(s->is_open()) s->close();
            f->closed = true;
            f->setProp("closed", Boolean::getInst(true));
        }
        return Null::getInst();
    }));

    fsmod->setProp("File", fileCls);
    fsmod->setProp("open", makeFunc(open));

    // ---- 整文件读写 ----
    fsmod->setProp("read", makeFunc([this](jualist& args) -> Value* {
        string path = argStr(args, 0, "fs.read()");
        std::ifstream in(toPath(path), std::ios::binary);
        if(!in.is_open()) throw new JuaError("fs: read " + path + ": cannot open");
        std::ostringstream ss;
        ss << in.rdbuf();
        return new String(this, ss.str());
    }));
    fsmod->setProp("readAsBuffer", makeFunc([this](jualist& args) -> Value* {
        string path = argStr(args, 0, "fs.readAsBuffer()");
        std::ifstream in(toPath(path), std::ios::binary);
        if(!in.is_open()) throw new JuaError("fs: read " + path + ": cannot open");
        std::ostringstream ss;
        ss << in.rdbuf();
        return bufferOf(this, ss.str());
    }));
    fsmod->setProp("write", makeFunc([this](jualist& args) -> Value* {
        string path = argStr(args, 0, "fs.write()");
        auto [data, len] = dataOf(args.size() > 1 ? args[1] : nullptr, "fs.write()");
        std::ofstream out(toPath(path), std::ios::binary | std::ios::trunc);
        if(!out.is_open()) throw new JuaError("fs: write " + path + ": cannot open");
        out.write(data, (std::streamsize)len);
        if(!out) throw new JuaError("fs: write " + path + ": write failed");
        return Null::getInst();
    }));
    fsmod->setProp("append", makeFunc([this](jualist& args) -> Value* {
        string path = argStr(args, 0, "fs.append()");
        auto [data, len] = dataOf(args.size() > 1 ? args[1] : nullptr, "fs.append()");
        std::ofstream out(toPath(path), std::ios::binary | std::ios::app);
        if(!out.is_open()) throw new JuaError("fs: append " + path + ": cannot open");
        out.write(data, (std::streamsize)len);
        if(!out) throw new JuaError("fs: append " + path + ": write failed");
        return Null::getInst();
    }));

    // ---- 查询 ----
    fsmod->setProp("exists", makeFunc([](jualist& args) -> Value* {
        string path = argStr(args, 0, "fs.exists()");
        std::error_code ec;
        bool ok = fs::exists(toPath(path), ec) && !ec;
        return Boolean::getInst(ok);
    }));
    fsmod->setProp("stat", makeFunc([this](jualist& args) -> Value* {
        string path = argStr(args, 0, "fs.stat()");
        std::error_code ec;
        auto p = toPath(path);
        auto st = fs::status(p, ec);
        if(ec || !fs::exists(st)) return Null::getInst();
        auto obj = new Object(this);
        obj->setProp("type", new String(this, typeName(st)));
        double size = fs::is_regular_file(st) ? (double)fs::file_size(p, ec) : 0.0;
        if(ec) size = 0;
        obj->setProp("size", new Number(this, size));
        obj->setProp("mtime", new Number(this, mtimeMs(p, ec)));
        return obj;
    }));
    fsmod->setProp("list", makeFunc([this](jualist& args) -> Value* {
        string path = argStr(args, 0, "fs.list()");
        bool withType = argBool(args, 1, "fs.list()");
        std::error_code ec;
        auto p = toPath(path);
        if(!fs::is_directory(p, ec) || ec)
            throw new JuaError("fs: list " + path + ": not a directory");
        std::vector<std::pair<string, string>> entries;
        for(auto it = fs::directory_iterator(p, ec); it != fs::directory_iterator(); it.increment(ec)){
            if(ec) throwIO("list", path, ec);
            auto st = it->status(ec);
            entries.emplace_back(fromPath(it->path().filename()), typeName(st));
        }
        if(ec) throwIO("list", path, ec);
        std::sort(entries.begin(), entries.end());
        auto arr = new Array(this, {});
        for(auto& [name, type]: entries){
            if(withType){
                auto item = new Object(this);
                item->setProp("name", new String(this, name));
                item->setProp("type", new String(this, type));
                arr->items.push_back(item);
            }else{
                arr->items.push_back(new String(this, name));
            }
        }
        return arr;
    }));

    // ---- 目录与改名 ----
    fsmod->setProp("mkdir", makeFunc([this](jualist& args) -> Value* {
        string path = argStr(args, 0, "fs.mkdir()");
        bool recursive = argBool(args, 1, "fs.mkdir()");
        std::error_code ec;
        auto p = toPath(path);
        if(recursive){
            if(fs::exists(p, ec)){
                if(!fs::is_directory(p, ec))
                    throw new JuaError("fs: mkdir " + path + ": exists and is not a directory");
                return Null::getInst();
            }
            fs::create_directories(p, ec);
        }else{
            if(fs::exists(p, ec))
                throw new JuaError("fs: mkdir " + path + ": already exists");
            fs::create_directory(p, ec);
        }
        if(ec) throwIO("mkdir", path, ec);
        return Null::getInst();
    }));
    fsmod->setProp("remove", makeFunc([this](jualist& args) -> Value* {
        string path = argStr(args, 0, "fs.remove()");
        bool recursive = argBool(args, 1, "fs.remove()");
        std::error_code ec;
        auto p = toPath(path);
        if(!fs::exists(p, ec))
            throw new JuaError("fs: remove " + path + ": no such file or directory");
        if(recursive){
            fs::remove_all(p, ec);
        }else{
            if(fs::is_directory(p, ec) && !fs::is_empty(p, ec))
                throw new JuaError("fs: remove " + path + ": directory not empty");
            fs::remove(p, ec);
        }
        if(ec) throwIO("remove", path, ec);
        return Null::getInst();
    }));
    fsmod->setProp("rename", makeFunc([this](jualist& args) -> Value* {
        string from = argStr(args, 0, "fs.rename()");
        string to = argStr(args, 1, "fs.rename()");
        std::error_code ec;
        fs::rename(toPath(from), toPath(to), ec);
        if(ec) throwIO("rename", from, ec);
        return Null::getInst();
    }));

    return fsmod;
}

} // namespace Jua
