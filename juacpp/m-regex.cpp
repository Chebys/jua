#include "jua-value.h"
#include "jua-vm.h"
#include <regex>
#include <string>
#include <vector>

using namespace Jua;
using std::string;

namespace {

// 标志规范化：去重、排序为 "gimsy"，校验合法性。
// 返回 false 表示存在非法标志。
bool normalizeFlags(const string& in, string& out){
    bool has[256] = {false};
    for(char c: in){
        unsigned char uc = (unsigned char)c;
        if(c != 'g' && c != 'i' && c != 'm' && c != 's' && c != 'y')
            return false;
        if(has[uc]) return false; // 重复标志非法
        has[uc] = true;
    }
    out.clear();
    const char order[] = "gimsy";
    for(char c: order) if(has[(unsigned char)c]) out.push_back(c);
    return true;
}

// 把 Jua 模式串中的命名捕获 (?<name>...) 转换为 std::regex ECMAScript
// 能接受的普通捕获 (...)，并记录 name→组号映射。同时保留所有其它构造
// （非捕获 (?:...)、前瞻 (?=...)/(?!...)、反向引用 \1-\9 等）。
//
// 字节语义：std::regex 以 char 为单位，且 ECMAScript 语法下 \d/\w/\s 限
// ASCII、. 默认不匹配 \n，与规范一致。
//
// 返回 false 表示模式非法（命名捕获组名缺失或为空）。
bool translatePattern(const string& src, string& out, std::vector<string>& names){
    out.clear();
    names.clear();
    names.push_back(""); // 组 0 是整体匹配，占位
    size_t i = 0;
    size_t n = src.size();
    while(i < n){
        char c = src[i];
        if(c == '\\'){
            // 反斜杠转义：原样复制两字节（不足两字节时复制剩余）
            out.push_back('\\');
            i++;
            if(i < n){ out.push_back(src[i]); i++; }
            continue;
        }
        if(c == '['){
            // 字符类：原样复制到匹配的 ]，内部 \] 不结束
            out.push_back('[');
            i++;
            if(i < n && src[i] == '^'){ out.push_back('^'); i++; }
            if(i < n && src[i] == ']'){ out.push_back(']'); i++; } // 首个 ] 当字面量
            while(i < n && src[i] != ']'){
                if(src[i] == '\\'){
                    out.push_back('\\'); i++;
                    if(i < n){ out.push_back(src[i]); i++; }
                }else{
                    out.push_back(src[i]); i++;
                }
            }
            if(i < n){ out.push_back(']'); i++; }
            continue;
        }
        if(c == '('){
            // 判断是否命名捕获 (?<name>...)
            if(i + 3 < n && src[i+1] == '?' && src[i+2] == '<' && src[i+3] != '=' && src[i+3] != '!'){
                // 命名捕获：取 name 直到 '>'
                size_t j = i + 3;
                string name;
                while(j < n && src[j] != '>'){
                    name.push_back(src[j]);
                    j++;
                }
                if(j >= n || name.empty()) return false; // 缺 > 或 name 为空
                // name 合法性：字母或下划线开头，后接字母/数字/下划线
                if(!((name[0] >= 'a' && name[0] <= 'z') ||
                     (name[0] >= 'A' && name[0] <= 'Z') ||
                     name[0] == '_'))
                    return false;
                for(char nc: name){
                    if(!((nc >= 'a' && nc <= 'z') ||
                         (nc >= 'A' && nc <= 'Z') ||
                         (nc >= '0' && nc <= '9') ||
                         nc == '_'))
                        return false;
                }
                names.push_back(name);
                out.push_back('(');
                i = j + 1; // 跳过 '>'
                continue;
            }
            // 其它分组构造：(?:...)、(?=...)、(?!...)、普通 (...) 原样复制起始 '('
            if(i + 1 < n && src[i+1] == '?'){
                // 非捕获/前瞻：原样复制 "(?"，不增加捕获组计数
                out.push_back('(');
                out.push_back('?');
                i += 2;
                // 后顾 (?<= / (?<! 不支持：原样透传给 std::regex，让其报语法错
                continue;
            }
            // 普通捕获组
            names.push_back(""); // 匿名
            out.push_back('(');
            i++;
            continue;
        }
        out.push_back(c);
        i++;
    }
    return true;
}

// 从 regex 实例读取字符串属性
static string getStrProp(Value* self, const char* key){
    auto obj = static_cast<Object*>(self);
    auto v = obj->getOwn(key);
    if(!v || v->type != Value::Str) return string();
    return static_cast<String*>(v)->value;
}

static bool hasFlag(Value* self, char f){
    string flags = getStrProp(self, "flags");
    return flags.find(f) != string::npos;
}

// 读取 lastIndex，默认 0。越界（负数或大于输入长度）由调用者处理。
static int64_t getLastIndex(Value* self){
    auto obj = static_cast<Object*>(self);
    auto v = obj->getOwn("lastIndex");
    if(!v || v->type != Value::Num) return 0;
    double d = static_cast<Number*>(v)->value;
    if(!(d >= 0)) return 0; // NaN 或负数视为 0
    return (int64_t)d;
}

static void setLastIndex(Value* self, int64_t idx){
    static_cast<Object*>(self)->setProp("lastIndex", new Number(self->vm, (double)idx));
}

// 从 jua 值取字符串实参
static string argStr(const jualist& args, size_t i, const char* who){
    if(i >= args.size() || args[i]->type != Value::Str)
        throw new JuaTypeError(string(who) + ": argument " + std::to_string(i) + " must be a string");
    return static_cast<String*>(args[i])->value;
}

// 把 pattern+flags 编译并装入 Regex 实例的内部槽位（re/groupNames），
// 同时把 source/flags/lastIndex 设为可见属性。模式或标志非法时抛
// JuaError(Kind::Syntax)。init 与 buildRegexInstance 共用本函数。
static void compileInto(Regex* rx, const string& pattern, const string& flagsIn){
    string flags;
    if(!normalizeFlags(flagsIn, flags))
        throw new JuaError("invalid regex flags: " + flagsIn, JuaError::Kind::Syntax);

    string translated;
    std::vector<string> names;
    if(!translatePattern(pattern, translated, names))
        throw new JuaError("invalid regex pattern: " + pattern, JuaError::Kind::Syntax);

    // 组装 std::regex 标志（ECMAScript 语法为基线）。
    // s 标志（. 匹配 \n）std::regex 无对应标志，靠下面的模式改写实现。
    auto opts = std::regex::ECMAScript;
    if(flags.find('i') != string::npos) opts |= std::regex::icase;
    if(flags.find('m') != string::npos) opts |= std::regex::multiline;

    // s 标志：把字符类外、未转义的 . 改写为 [\s\S]
    if(flags.find('s') != string::npos){
        string rewritten;
        rewritten.reserve(translated.size() + 16);
        size_t i = 0, n = translated.size();
        bool inClass = false;
        while(i < n){
            char c = translated[i];
            if(c == '\\' && i + 1 < n){
                rewritten.push_back('\\');
                rewritten.push_back(translated[i+1]);
                i += 2;
                continue;
            }
            if(c == '['){
                inClass = true;
                rewritten.push_back('[');
                i++;
                if(i < n && translated[i] == '^'){ rewritten.push_back('^'); i++; }
                if(i < n && translated[i] == ']'){ rewritten.push_back(']'); i++; }
                continue;
            }
            if(c == ']' && inClass){
                inClass = false;
                rewritten.push_back(']');
                i++;
                continue;
            }
            if(c == '.' && !inClass){
                rewritten += "[\\s\\S]";
                i++;
                continue;
            }
            rewritten.push_back(c);
            i++;
        }
        translated = rewritten;
    }

    try{
        rx->re = std::regex(translated, opts);
    }catch(const std::regex_error&){
        throw new JuaError("invalid regex pattern: " + pattern, JuaError::Kind::Syntax);
    }
    rx->groupNames = std::move(names);

    // 可见属性
    rx->setProp("source", new String(rx->vm, pattern));
    rx->setProp("flags", new String(rx->vm, flags));
    rx->setProp("lastIndex", new Number(rx->vm, 0));
}

} // namespace

namespace Jua {

Regex::Regex(VM* vm_): Object(vm_, vm_->RegexProto){}

// 把 Value* 转为 Regex*；非 regex 实例返回 nullptr。
Regex* asRegex(Value* self){
    if(!self || !self->isType(Regex::type_id)) return nullptr;
    return static_cast<Regex*>(self);
}

// 执行一次匹配的核心逻辑。pos 为起始字节下标。
// sticky(y) 标志要求匹配必须从 pos 开始；否则在 pos 之后任意位置匹配。
// 用 std::regex_search(begin, end) 搜索，sticky 下额外校验匹配起点 == pos。
bool doMatch(Regex* rx, const string& input, int64_t pos,
             bool sticky, std::smatch& m_out){
    if(pos < 0 || pos > (int64_t)input.size()) return false;
    auto begin = input.begin() + pos;
    auto end = input.end();
    if(!std::regex_search(begin, end, m_out, rx->re)) return false;
    if(sticky && m_out[0].first != input.begin() + pos) return false;
    return true;
}

// 把 smatch 构造为 Jua 返回数组：[0]=整体, [1..n]=捕获组，
// 附带 index/input/groups 属性。未参与匹配的组为 null。
Array* buildMatchResult(VM* vm, const std::smatch& m, const string& input, Regex* rx){
    jualist items;
    // [0] 整体匹配
    items.push_back(new String(vm, m[0].str()));
    // [1..n] 捕获组
    for(size_t i = 1; i < m.size(); i++){
        if(m[i].matched){
            items.push_back(new String(vm, m[i].str()));
        }else{
            items.push_back(Null::getInst());
        }
    }
    auto arr = new Array(vm, items);
    arr->setProp("index", new Number(vm, (double)(m[0].first - input.begin())));
    arr->setProp("input", new String(vm, input));
    // groups：仅当存在命名捕获时构造对象，否则 null
    const auto& names = rx->groupNames;
    bool hasNamed = false;
    for(size_t i = 1; i < names.size(); i++){
        if(!names[i].empty()){ hasNamed = true; break; }
    }
    if(hasNamed){
        auto groups = new Object(vm, vm->ObjectProto);
        for(size_t i = 1; i < names.size(); i++){
            if(names[i].empty()) continue;
            if(m[i].matched){
                groups->setProp(names[i], new String(vm, m[i].str()));
            }else{
                groups->setProp(names[i], Null::getInst());
            }
        }
        arr->setProp("groups", groups);
    }else{
        arr->setProp("groups", Null::getInst());
    }
    return arr;
}

// 替换占位符替换：把 replacement 中的 $$/$&/$1-$9/$<name>/$`/$' 替换为实际文本。
string applyReplacement(const string& tpl, const std::smatch& m,
                        const string& input, Regex* rx){
    const auto& names = rx->groupNames;
    string out;
    size_t i = 0;
    size_t n = tpl.size();
    auto groupStr = [&](size_t idx) -> string {
        if(idx >= m.size() || !m[idx].matched) return string();
        return m[idx].str();
    };
    while(i < n){
        char c = tpl[i];
        if(c != '$'){ out.push_back(c); i++; continue; }
        i++; // 跳过 $
        if(i >= n){ out.push_back('$'); break; }
        char d = tpl[i];
        if(d == '$'){ out.push_back('$'); i++; continue; }
        if(d == '&'){ out += m[0].str(); i++; continue; }
        if(d == '`'){ out += string(input.begin(), m[0].first); i++; continue; }
        if(d == '\''){ out += string(m[0].second, input.end()); i++; continue; }
        if(d >= '1' && d <= '9'){
            size_t idx = (size_t)(d - '0');
            out += groupStr(idx);
            i++;
            continue;
        }
        if(d == '<'){
            // 命名捕获 $<name>
            size_t j = i + 1;
            string name;
            while(j < n && tpl[j] != '>'){ name.push_back(tpl[j]); j++; }
            if(j >= n){
                // 未闭合：原样输出
                out.push_back('$');
                out.push_back('<');
                i++;
                continue;
            }
            // 查找 name 对应的组号
            bool found = false;
            for(size_t k = 1; k < names.size(); k++){
                if(names[k] == name){
                    out += groupStr(k);
                    found = true;
                    break;
                }
            }
            if(!found) out += ""; // 未命名匹配的组：空串
            i = j + 1;
            continue;
        }
        // 未知占位符：原样输出 $ 并把 d 当普通字符处理
        out.push_back('$');
        out.push_back(d);
        i++;
    }
    return out;
}

Object* VM::makeRegex(){
    // regex 是标准可构造类，用 buildClass。constructor 接收初始化参数（类自身已被
    // buildClass 的 __call pop_front 移除），返回 new Regex(this)（原型自动为 RegexProto=cls）。
    // exec/test/__match 挂在 cls（buildClass 返回值，实例原型）上。
    auto cls = buildClass([this](jualist& args) -> Value* {
        string pattern;
        if(!args.empty()){
            if(args[0]->type != Value::Str)
                throw new JuaTypeError("regex(pattern): pattern must be a string");
            pattern = static_cast<String*>(args[0])->value;
        }
        string flagsIn;
        if(args.size() >= 2){
            if(args[1]->type != Value::Str)
                throw new JuaTypeError("regex(pattern, flags): flags must be a string");
            flagsIn = static_cast<String*>(args[1])->value;
        }
        auto rx = new Regex(this);
        compileInto(rx, pattern, flagsIn);
        return rx;
    });
    RegexProto = cls;

    // ---- exec ----
    cls->setProp("exec", makeFunc([this](jualist& args) -> Value* {
        if(args.size() < 2) throw new JuaTypeError("regex.exec() requires self and input");
        auto rx = asRegex(args[0]);
        if(!rx) throw new JuaTypeError("regex.exec(): self is not a regex instance");
        string input = argStr(args, 1, "regex.exec");
        bool g = hasFlag(rx, 'g');
        bool y = hasFlag(rx, 'y');
        int64_t start = (g || y) ? getLastIndex(rx) : 0;
        if(start < 0) start = 0;
        if(start > (int64_t)input.size())
            throw new JuaRangeError("regex.exec(): lastIndex out of range");

        std::smatch m;
        if(!doMatch(rx, input, start, y, m)){
            if(g || y) setLastIndex(rx, 0);
            return Null::getInst();
        }
        int64_t matchEnd = (int64_t)(m[0].second - input.begin());
        if(g || y) setLastIndex(rx, matchEnd);
        return buildMatchResult(this, m, input, rx);
    }));

    // ---- test ----
    cls->setProp("test", makeFunc([this](jualist& args){
        if(args.size() < 2) throw new JuaTypeError("regex.test() requires self and input");
        auto rx = asRegex(args[0]);
        if(!rx) throw new JuaTypeError("regex.test(): self is not a regex instance");
        string input = argStr(args, 1, "regex.test");
        bool g = hasFlag(rx, 'g');
        bool y = hasFlag(rx, 'y');
        int64_t start = (g || y) ? getLastIndex(rx) : 0;
        if(start < 0) start = 0;
        if(start > (int64_t)input.size())
            throw new JuaRangeError("regex.test(): lastIndex out of range");

        std::smatch m;
        bool ok = doMatch(rx, input, start, y, m);
        if(g || y){
            if(ok){
                setLastIndex(rx, (int64_t)(m[0].second - input.begin()));
            }else{
                setLastIndex(rx, 0);
            }
        }
        return Boolean::getInst(ok);
    }));

    // ---- __match 元方法：由 String.match 调用 ----
    cls->setProp("__match", makeFunc([this](jualist& args) -> Value* {
        if(args.size() < 2) throw new JuaTypeError("regex.__match() requires self and input");
        auto rx = asRegex(args[0]);
        if(!rx) throw new JuaTypeError("regex.__match(): self is not a regex instance");
        string input = argStr(args, 1, "regex.__match");
        bool g = hasFlag(rx, 'g');

        if(!g){
            std::smatch m;
            if(!doMatch(rx, input, 0, false, m)) return Null::getInst();
            return buildMatchResult(this, m, input, rx);
        }

        // g 标志：收集所有匹配文本
        jualist items;
        size_t pos = 0;
        while(pos <= input.size()){
            std::smatch m;
            if(!doMatch(rx, input, (int64_t)pos, false, m)) break;
            items.push_back(new String(this, m[0].str()));
            size_t matchEnd = (size_t)(m[0].second - input.begin());
            size_t matchStart = (size_t)(m[0].first - input.begin());
            if(matchEnd == matchStart){
                // 空匹配：前进一字节避免死循环
                pos = matchEnd + 1;
            }else{
                pos = matchEnd;
            }
        }
        return new Array(this, items);
    }));

    // ---- matchAll 迭代器原型：所有迭代器共用 ----
    // 元方法只查原型，所以 next 必须挂在原型上；实例只持有 _re/_input/_pos。
    MatchAllIterProto = new Object(this, ObjectProto);
    MatchAllIterProto->setProp("next", makeFunc([this](jualist& a) -> Value* {
        if(a.empty()) throw new JuaTypeError("matchAll iterator.next() requires self");
        auto it = static_cast<Object*>(a[0]);
        auto reVal = it->getOwn("_re");
        auto inVal = it->getOwn("_input");
        auto posVal = it->getOwn("_pos");
        if(!reVal || !inVal || !posVal)
            throw new JuaError("matchAll iterator: invalid state");
        auto cr = asRegex(reVal);
        if(!cr) throw new JuaError("matchAll iterator: invalid regex");
        string input = static_cast<String*>(inVal)->value;
        int64_t pos = (int64_t)static_cast<Number*>(posVal)->value;
        auto fv = cr->getOwn("flags");
        string fs = (fv && fv->type == Value::Str) ? static_cast<String*>(fv)->value : string();
        bool y = fs.find('y') != string::npos;
        std::smatch m;
        bool ok = doMatch(cr, input, pos, y, m);
        auto res = new Object(this, ObjectProto);
        if(!ok){
            res->setProp("done", Boolean::getInst(true));
            return res;
        }
        int64_t matchEnd = (int64_t)(m[0].second - input.begin());
        int64_t matchStart = (int64_t)(m[0].first - input.begin());
        // 空匹配前进一字节，避免 next 永远返回同一条
        int64_t nextPos = (matchEnd == matchStart) ? matchEnd + 1 : matchEnd;
        it->setProp("_pos", new Number(this, (double)nextPos));
        res->setProp("done", Boolean::getInst(false));
        res->setProp("value", buildMatchResult(this, m, input, cr));
        return res;
    }));

    return cls;
}

Regex* VM::buildRegexInstance(const string& pattern, const string& flags){
    if(!RegexProto)
        throw new JuaError("regex module not initialized");
    auto rx = new Regex(this);
    compileInto(rx, pattern, flags);
    return rx;
}

} // namespace Jua
