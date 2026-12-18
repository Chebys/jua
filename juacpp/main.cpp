#include <iostream>
#include <fstream>
#include <filesystem>
#include <cstdlib>
#include "jua-vm.h"
#include "jua-syntax.h"

#ifdef _WIN32
#include <windows.h>
#include <io.h>
#ifndef ENABLE_VIRTUAL_TERMINAL_PROCESSING
#define ENABLE_VIRTUAL_TERMINAL_PROCESSING 0x0004
#endif
#else
#include <unistd.h>
#endif

using namespace Jua;
namespace fs = std::filesystem;
using std::cout;

static void SetConsoleToUTF8(){
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);  // 输出编码
    SetConsoleCP(CP_UTF8);        // 输入编码
#endif
}

// 终端颜色：只在真正的终端上输出 ANSI 序列；管道/重定向与 NO_COLOR 时关闭。
// Windows 控制台还要先打开虚拟终端处理，老控制台打不开就退回无色。
static bool colorOut = false;
static bool colorErr = false;
static bool enableVT(DWORD id){
#ifdef _WIN32
    HANDLE h = GetStdHandle(id);
    DWORD mode;
    if(!GetConsoleMode(h, &mode)) return false;
    if(mode & ENABLE_VIRTUAL_TERMINAL_PROCESSING) return true;
    return SetConsoleMode(h, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING) != 0;
#else
    return true;
#endif
}static bool isTerminal(FILE* f){
#ifdef _WIN32
    return _isatty(_fileno(f)) != 0;
#else
    return isatty(fileno(f)) != 0;
#endif
}
static void initColor(){
    bool noColor = false;
    if(const char* env = std::getenv("NO_COLOR"))
        noColor = *env != '\0';
#ifdef _WIN32
    colorOut = !noColor && isTerminal(stdout) && enableVT(STD_OUTPUT_HANDLE);
    colorErr = !noColor && isTerminal(stderr) && enableVT(STD_ERROR_HANDLE);
#else
    colorOut = !noColor && isTerminal(stdout);
    colorErr = !noColor && isTerminal(stderr);
#endif
}
static const char* RESET = "\x1b[0m";
static std::string paint(bool enabled, const char* code, const std::string& s){
    if(!enabled) return s;
    return std::string(code) + s + RESET;
}
// 颜色代码：提示青、回显灰、错误与回溯用红（#ce4b53，标准红 #c50f1f 与淡红 #d78787 的平均）
static const char* CYAN = "\x1b[36m";
static const char* GRAY = "\x1b[90m";
static const char* RED = "\x1b[38;2;206;75;83m";

// print 的转换由宿主决定（见 抽象操作.md），不必等于 ToString。
// 官方实现：没有 toString 元方法的对象显示其键，便于调试。
static std::string renderForPrint(Value* v){
    if(v->type == Value::Obj && !v->getMetaMethod("toString"))
        return v->safeToString();
    return v->toString();
}

struct JuaRuntime: VM{
    const char* main; //主模块名称
    fs::path cwd;
    bool failed = false; //本次运行是否已经报过错（决定退出码）
    JuaRuntime(const char* name, fs::path _cwd=fs::current_path()): main(name), cwd(_cwd){
        auto api = new Object(this);
        api->setProp("version", new String(this, "JuaRuntime 0.1"));
        //GC 诊断接口（宿主 API，不属于语言）
        api->setProp("collect", makeFunc([this](jualist&){
            return new Number(this, (double)collect());
        }));
        api->setProp("liveValues", makeFunc([this](jualist&){
            return new Number(this, (double)liveCount());
        }));
        api->setProp("gcStats", makeFunc([this](jualist&){
            auto stats = new Object(this);
            stats->setProp("collections", new Number(this, (double)collectedCount));
            stats->setProp("freed", new Number(this, (double)freedCount));
            stats->setProp("live", new Number(this, (double)liveCount()));
            return stats;
        }));
        api->setProp("alert", makeFunc([this](jualist& args){
            if(args.size() < 1) throw new JuaError("api.alert() requires at least 1 argument");
            auto msg = args[0];
            cout << "Runtime.alert: " << msg->toString() << '\n';
            return Null::getInst();
        }));
        _G->setProp("Runtime", api);
    }
    void run(){
        string script;
        try{
            script = findModule(main);
        }catch(JuaError* e){
            j_stderr(e);
            return;
        }
        VM::run(script);
    }
    std::string findModule(const std::string& name){
        fs::path fp = cwd/(name+".jua");
        std::fstream file(fp, std::ios_base::in);
        if(!file.is_open()){
            std::string err = "未找到模块：";
            throw new JuaError(err + name);
        }
        size_t len = fs::file_size(fp);
        string script(len, '\0');
        file.read(&script[0], len);
        //cout<<script<<'\n';
        return script;
    }
    void j_stdout(const jualist& vals){
        size_t len = vals.size();
        if(!len)cout << '\n';
        std::string str(renderForPrint(vals[0]));
        for(size_t i=1; i<len; i++){
            str.push_back('\t');
            str.append(renderForPrint(vals[i]));
        }
        cout << str << '\n';
    };
    static const char* errorName(const JuaError* e){
        switch(e->kind){
            case JuaError::Kind::Type:      return "TypeError";
            case JuaError::Kind::Range:     return "RangeError";
            case JuaError::Kind::Reference: return "ReferenceError";
            case JuaError::Kind::Syntax:    return "SyntaxError";
            default:                        return "Error";
        }
    }
    static void printFrames(const JuaError* err){
        for(auto& frame: err->frames)
            std::cerr << paint(colorErr, RED, "    at " + frame) << '\n';
    }
    void j_stderr(JuaError* err){
        //错误走 stderr，并标记本次运行失败；CLI 模式据此给出退出码
        cout.flush();
        //throw 出来的 Error 对象按它自己的 toString 打印
        if(auto withVal = dynamic_cast<JuaErrorWithVal*>(err)){
            if(withVal->val && withVal->val->isInst(ErrorProto)){
                std::cerr << paint(colorErr, RED, withVal->val->toString()) << '\n';
                printFrames(err);
                std::cerr.flush();
                failed = true;
                return;
            }
        }
        if(auto syn = dynamic_cast<JuaSyntaxError*>(err))
            std::cerr << paint(colorErr, RED, syn->toDebugString()) << '\n'; //带行列号
        else
            std::cerr << paint(colorErr, RED, std::string(errorName(err)) + ": " + err->message) << '\n';
        printFrames(err);
        std::cerr.flush();
        failed = true;
    }
};

// REPL 输入的三种状态
enum class InputStatus{
    Complete,   // 能解析出完整的函数体，可以执行
    Incomplete, // 输入在末尾处用完了，继续读下一行
    Error       // 真的写错了
};

// 尝试把 source 解析成一个函数体。成功时 *body 有效；
// 失败时 *err 有效，由调用者释放。
static InputStatus tryParse(const std::string& source, FunctionBody** body, JuaSyntaxError** err){
    try{
        *body = parse(source);
        *err = nullptr;
        return InputStatus::Complete;
    }catch(JuaSyntaxError* e){
        *body = nullptr;
        *err = e;
        return e->incomplete ? InputStatus::Incomplete : InputStatus::Error;
    }
}

// 单个表达式语句：REPL 直接把它的值写出来。
// 不是表达式语句时返回 nullptr（jua 的值不会是 nullptr，null 也是单例）。
static Value* evalSingleExpression(FunctionBody* body, Scope* env){
    if(body->statements.size() != 1) return nullptr;
    auto stmt = dynamic_cast<ExprStatement*>(body->statements[0]);
    if(!stmt) return nullptr;
    return stmt->expr->calc(env);
}

// REPL：读到能构成完整语句时立即执行，不再依赖分号。
int runRepl(bool strict){
    cout << "Jua REPL. Input runs as soon as it forms a complete statement.\n";
    cout << "Type 'exit' to quit, Ctrl+D (Ctrl+Z on Windows) to leave.\n";
    JuaRuntime rt("<repl>");
    rt.strictMode = strict;
    //整个 REPL 会话共用一个作用域，上一行声明的变量下一行才能用。
    //它是宿主长期持有的值，必须登记为 GC 根，否则会被回收。
    auto replEnv = new Scope(rt._G);
    rt.own(replEnv);

    std::string buffer;
    while(true){
        cout << paint(colorOut, CYAN, buffer.empty() ? ">>> " : "... ") << std::flush;
        std::string line;
        if(!std::getline(std::cin, line)) break; // EOF：丢弃未完成的输入并退出
        if(buffer.empty()){
            if(line == "exit" || line == "exit;") break;
            // 空行直接忽略，免得把空输入当成一条语句
            if(line.find_first_not_of(" \t\r") == std::string::npos) continue;
        }
        buffer += line;
        buffer += '\n';

        FunctionBody* body = nullptr;
        JuaSyntaxError* syn = nullptr;
        auto status = tryParse(buffer, &body, &syn);
        if(status == InputStatus::Incomplete){
            delete syn;
            continue; // 继续读：提示符会变成 "... "
        }
        if(status == InputStatus::Error){
            rt.j_stderr(syn);
            delete syn;
            buffer.clear();
            continue;
        }
        try{
            auto val = evalSingleExpression(body, replEnv);
            if(!val)
                body->exec(replEnv);
            else{
                //输出可能走 toString 元方法，期间要保活这个值
                RootGuard guard(&rt);
                rt.gcRoots.push_back(val);
                //加标记，与 print 的输出区分开；只给前缀上色，值本身保持原样
                cout << paint(colorOut, GRAY, "> ") << renderForPrint(val) << '\n';
            }
        }catch(JuaError* e){
            rt.j_stderr(e);
            delete e;
        }catch(const std::string& s){
            std::cerr << s << '\n';
        }catch(const char* s){
            std::cerr << s << '\n';
        }
        buffer.clear();
    }
    return 0;
}

int main(int argc, char* argv[]){
    SetConsoleToUTF8();
    initColor();

    // 选项：--strict / --no-strict 决定模式。省略时：REPL 非严格、运行模块严格。
    // 其余第一个非选项参数是模块名。
    bool modeSet = false;
    bool strict = true;
    bool haveModule = false;
    std::string module;
    for(int i=1; i<argc; i++){
        std::string arg = argv[i];
        if(arg == "--strict"){
            strict = true;
            modeSet = true;
        }else if(arg == "--no-strict"){
            strict = false;
            modeSet = true;
        }else if(arg.rfind("--", 0) == 0){
            std::cerr << "未知选项：" << arg << '\n';
            std::cerr << "用法：jua [--strict | --no-strict] [模块名]\n";
            return 2;
        }else if(!haveModule){
            module = arg;
            haveModule = true;
        }else{
            std::cerr << "多余的参数：" << arg << '\n';
            return 2;
        }
    }
    if(!haveModule)
        return runRepl(modeSet ? strict : false);

    //带参数：运行一个模块。退出码 0 = 成功，1 = 失败，2 = 用法错误
    try{
        JuaRuntime rt(module.c_str());
        rt.strictMode = modeSet ? strict : true;
        rt.run();
        return rt.failed ? 1 : 0;
    }catch(JuaError* e){
        std::cerr << e->toDebugString() << '\n';
        delete e;
        return 1;
    }catch(const std::string& s){
        std::cerr << s << '\n';
        return 1;
    }catch(const char* s){
        std::cerr << s << '\n';
        return 1;
    }catch(const std::exception& e){
        std::cerr << "std::exception: " << e.what() << '\n';
        return 1;
    }catch(...){
        std::cerr << "unknown error\n";
        return 1;
    }
}