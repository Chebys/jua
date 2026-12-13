#include "jua-syntax.h"
#include <bitset>
#include <unordered_set>
using std::string;
typedef std::bitset<128> CharSet;
typedef std::unordered_set<string> StrSet;

bool testChar(const CharSet& set, const char& c){
    if(c & 0x80)return false;
    return set.test(c);
}
static CharSet alphaChars = [](){
    CharSet alphaChars;
    for(char c='A'; c<='Z'; c++){
        alphaChars.set(c);
        alphaChars.set(c+'a'-'A');
    }
    return alphaChars;
}();
static CharSet numChars = [](){
    CharSet numChars;
    for(char c='0'; c<='9'; c++)numChars.set(c);
    return numChars;
}();
static CharSet wordChars = [](){
    CharSet wordChars(alphaChars);
    wordChars.set('_');
    wordChars |= numChars;
    return wordChars;
}();
static CharSet hexChars = [](){
    CharSet hexChars;
    for(char c='0'; c<='9'; c++)hexChars.set(c);
    for(char c='A'; c<='F'; c++){
        hexChars.set(c);
        hexChars.set(c+'a'-'A');
    }
    return hexChars;
}();
static CharSet whiteChars = [](){
    const char _white[] = " \t\r\v\f\n";
    CharSet whiteChars;
    for(char c: _white)
        whiteChars.set(c);
    return whiteChars;
}();
static const char _sepchars[] = "()[]{}.,:;?";
static CharSet sepchars = [](){
    CharSet sepchars;
    for(char c: _sepchars)
        sepchars.set(c);
    return sepchars;
}();
static StrSet assigners{"=", "+=", "-=", "*=", "/=", "%=", "&&=", "||="};
static StrSet seprators = [](){
    StrSet seprators(assigners);
    for(char c: _sepchars)
        seprators.insert(string(1, c));
    seprators.insert("?.");
    seprators.insert("?:");
    return seprators;
}();
static StrSet keywords{"as", "break", "continue", "case", "else", "false", "for", "fun", "if", "in", "is", "let", "local", "null", "return", "switch", "true", "while"};
static StrSet sym3;
static StrSet sym2;
static CharSet symchars;
static void regSymStr(const string& str){
    if(str.size()==3)
        sym3.insert(str);
    else if(str.size()==2)
        sym2.insert(str);
    for(char c: str)
        if(c<'a'||c>'z')
            symchars.set(c);
}
static bool initSym(){
    for(string str: seprators)
        regSymStr(str);
    for(auto oper: uniOpers)
        regSymStr(oper.first);
    for(auto oper: binOpers)
        regSymStr(oper.first);
    return true;
}
namespace JuaParser{
    static bool _ = initSym();
}
bool validWordStart(char c){
    return ('a'<=c && c<='z') || ('A'<=c && c<='Z') || c=='_';
}
bool isHex(char c){
    return ('0'<=c && c<='9') || ('a'<=c && c<='f') || ('A'<=c && c<='F');
}
int hexVal(char c){
    if('0'<=c && c<='9')return c-'0';
    if('a'<=c && c<='f')return c-'a'+10;
    if('A'<=c && c<='F')return c-'A'+10;
    return -1; //不是十六进制数字
}

JuaSyntaxError* missing(char c, bool incomplete=false){
    string msg;
    if(c=='\''){
        msg = "Missing \"'\"";
    }else{
        msg = "Missing '";
        msg.push_back(c);
        msg.push_back('\'');
    }
    return new JuaSyntaxError(msg, -1, -1, -1, incomplete);
}
JuaSyntaxError* unexpected(string str){
    string msg = "Unexpected \"";
    msg.append(str);
    msg.push_back('"');
    return new JuaSyntaxError(msg, -1, -1, -1);
}
JuaSyntaxError* unexpected(string une, string e){
    auto err = unexpected(une);
    err->message.append("; Expect \"");
    err->message.append(e);
    err->message.push_back('"');
    return err;
}

struct Token{
    enum Type{SEP, UNIOP, BINOP, WORD, NUM, STR, DQ_STR, PAREN, BRACKET, BRACE};
    Type type;
    string str; //用于 STR 时，储存实际值
    bool isKeyword;
    bool isBinop;
    bool isValidVarname;
    Token(Type t, const string& s): type(t), str(s){
        //d_log(s);
        isKeyword = keywords.contains(s);
        isBinop = binOpers.contains(s);
        isValidVarname = type==WORD && !isKeyword;
    }
    static Token* symbol(const string& s){
        Type t;
        if(uniOpers.contains(s))t = UNIOP;
        else if(binOpers.contains(s))t = BINOP;
        else t = SEP;
        return new Token(t, s);
    }
};
struct TokensReader{
    virtual Token* read() = 0; //读完则报错
    string readStr(){ //读完则报错
        return read()->str;
    }
    virtual Token* preview() = 0; //读完则返回 nullptr
    string previewStr(){ //读完则返回空串
        auto next = preview();
        if(next)return next->str;
        return "";
    }
    void assertStr(const string& str){
        auto token = read();
		if(token->str != str)
			throw unexpected(token->str, str);
    }
    bool skipStr(const string& str){
        auto token = preview();
        if(token && token->str==str){
            read();
            return true;
        }
        return false;
    }
    bool end(){
        return !preview();
    }
    void assetEnd(){
        auto token = preview();
        if(token)throw unexpected(token->str);
    }
};

struct ListReader: TokensReader{
    std::vector<Token*> tokens;
    size_t pos;
    ListReader(std::vector<Token*> list): tokens(list){
        pos = 0;
    }
    Token* read(){
        if(pos >= tokens.size())throw new JuaSyntaxError("Unfinished input", -1, -1, -1, true);
        return tokens[pos++];
    }
    Token* preview(){
        if(pos >= tokens.size())return nullptr;
        return tokens[pos];
    }
};
struct Enclosure: Token{
    ListReader reader;
    Enclosure(Type t, std::vector<Token*> list): Token(t, "<Enclosure>"), reader(list){}
};
struct StrTmpl: Token{
    std::vector<string> strList;
    std::vector<Token*> tokenList;
	StrTmpl(std::vector<string> sl, std::vector<Token*> tl):
        Token(DQ_STR, "<StrTmpl>"), strList(sl), tokenList(tl){}
};

std::unordered_map<char, char> escape_map{
    {'a', '\a'}, {'b', '\b'}, {'f', '\f'},
    {'n', '\n'}, {'r', '\r'}, {'t', '\t'}, {'v', '\v'}
};

struct ScriptReader: TokensReader{
    string script;
    size_t pos = 0;
    size_t line = 1;
    size_t col = 0;
    Token* cache = nullptr;
    ScriptReader(const string& s): script(s){
        //跳过 UTF-8 BOM：不少 Windows 编辑器默认写入，否则首个字节会被当作未知字符
        if(script.size() >= 3
           && (unsigned char)script[0] == 0xEF
           && (unsigned char)script[1] == 0xBB
           && (unsigned char)script[2] == 0xBF)
            pos = 3;
    }
    Token* read();
    Token* preview();
    private:
    [[noreturn]] void throwError(const string& msg, bool incomplete=false){
        //d_log(msg);
        //必须抛指针：宿主与 try() 都只 catch JuaError*
        throw new JuaSyntaxError(msg, pos, line, col, incomplete);
    }
    char readChar(){
        if(eof())throwError("Unfinished input", true);
        char c = script[pos];
        forward(c=='\n');
        return c;
    }
    Token* doRead();
    void forward(bool newline=false){
        pos++;
        if(newline){
            line++;
            col = 0;
        }else{
            col++;
        }
    }
    void forwardx(size_t len){
        while(len--)forward();
    }
    bool eof(){
        return pos >= script.size();
    }
    bool skipWhite(){
        //若需要跳过多个空白符，则 while(skipWhite());
        if(eof())return false;
        char c = script[pos];
        if(testChar(whiteChars, c)){
            forward(c=='\n');
            return true;
        }
        return false;
    }
    bool skipComment();
    void skipVoid(){
        while(skipWhite());
        while(skipComment()){
            while(skipWhite());
        }
    }
    Token* readWord(char start){
        string word(1, start);
        while(!eof()){
            char c = script[pos];
            if(testChar(wordChars, c)){
                forward();
                word.push_back(c);
            }else{
                break;
            }
        }
        return new Token(Token::WORD, word);
    }
    bool readSimpleNum(string& start){
        //仅含0-9
        //不保证读入
        //读完时返回true
        while(!eof()){
            char next = script[pos];
            if(!testChar(numChars, next))return false;
            forward();
            start.push_back(next);
        }
        return true;
    }
    string readNum(char start){
        string num(1, start);
        //进制前缀：0x 0b 0o（大小写均可），之后至少要有一位数字
        if(start=='0' && !eof()){
            char p = script[pos];
            if(p=='x' || p=='X' || p=='b' || p=='B' || p=='o' || p=='O'){
                num.push_back(p);
                forward();
                size_t begin = num.size();
                while(!eof()){
                    char next = script[pos];
                    bool ok = (p=='x' || p=='X') ? isHex(next)
                            : (p=='b' || p=='B') ? (next=='0' || next=='1')
                            : (next >= '0' && next <= '7');
                    if(!ok)break;
                    forward();
                    num.push_back(next);
                }
                if(num.size() == begin)
                    throwError("invalid number literal: no digits after the base prefix");
                return num;
            }
        }
        if(readSimpleNum(num))return num;
        //小数部分
        if(script[pos]=='.' && pos+1<script.size() && testChar(numChars, script[pos+1])){
            num.push_back('.');
            forward();
            if(readSimpleNum(num))return num;
        }
        //指数部分
        if(script[pos]=='e' || script[pos]=='E'){
            num.push_back(script[pos]);
            forward();
            if(!eof() && (script[pos]=='+' || script[pos]=='-')){
                num.push_back(script[pos]);
                forward();
            }
            if(eof() || !testChar(numChars, script[pos]))
                throwError("invalid number literal: no digits in the exponent");
            readSimpleNum(num);
        }
        return num;
    }
    std::vector<Token*> readUntil(char end){
        //d_log("<Enclosure start>");
        std::vector<Token*> list;
        while(true){
            skipVoid();
            if(eof())throw missing(end, true);
            if(script[pos]==end){
                forward(); //假设 end 不是 newline
                return list;
            }
            list.push_back(doRead());
        }
    }
    string substr(size_t len){
        //超出末尾则返回剩余子串
        return script.substr(pos, len);
    }
    Token* readSymbol(char start){
        if(start=='(')return new Enclosure(Token::PAREN, readUntil(')'));
        if(start=='[')return new Enclosure(Token::BRACKET, readUntil(']'));
        if(start=='{')return new Enclosure(Token::BRACE, readUntil('}'));
        string str(1, start);
        if(sym3.contains(str.append(substr(2)))){
            forwardx(2);
            return Token::symbol(str);
        }
        str.resize(1);
        if(sym2.contains(str.append(substr(1)))){
            forward();
            return Token::symbol(str);
        }
        str.resize(1);
        return Token::symbol(str);
    }
    //把 `\` 之后的转义读入 out。可能产生多个字节（\u），因此不返回单个 char。
    void readEscape(string& out, bool allow_newline=false){
        //从 `\` 后开始读取
        char c = readChar();
        if(c=='x'){
            // \xXX：直接表示一个字节
            char hi = readChar(), lo = readChar();
            int h = hexVal(hi), l = hexVal(lo);
            if(h < 0 || l < 0)throwError("\\x requires exactly two hex digits");
            out.push_back((char)((h << 4) | l));
            return;
        }
        if(c=='u'){
            // \uXXXX：码点按 utf8 编码写入
            uint32_t cp = 0;
            for(int i=0; i<4; i++){
                int v = hexVal(readChar());
                if(v < 0)throwError("\\u requires exactly four hex digits");
                cp = cp * 16 + (uint32_t)v;
            }
            if(cp >= 0xD800 && cp <= 0xDFFF)
                throwError("\\u escape must not be a surrogate; only BMP code points are allowed");
            if(cp <= 0x7F){
                out.push_back((char)cp);
            }else if(cp <= 0x7FF){
                out.push_back((char)(0xC0 | (cp >> 6)));
                out.push_back((char)(0x80 | (cp & 0x3F)));
            }else{
                out.push_back((char)(0xE0 | (cp >> 12)));
                out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
                out.push_back((char)(0x80 | (cp & 0x3F)));
            }
            return;
        }
        if(c=='0'){
            // \0：空字符 U+0000。注意后面紧跟数字也不构成八进制转义
            out.push_back('\0');
            return;
        }
        if(c>='1' && c<='9')
            throwError("invalid numeric escape: only zero (NUL) is allowed");
        if(c=='\n' && !allow_newline)throwError("cannot wrap inside SQ string");
        if(escape_map.contains(c)){
            out.push_back(escape_map[c]);
            return;
        }
        out.push_back(c);
    }
    string readSQStr(){
        //从单引号之后开始读取
		//返回实际值
        string value;
        while(true){
            char c = readChar();
            if(c=='\'')return value;
            if(c=='\\')readEscape(value);
            else if(c=='\n')throwError("cannot wrap inside SQ string");
            else value.push_back(c);
        }
    }
    Token* readStrTmpl();
    std::pair<string, Token*> readDQStr();
    string readBQStr(){
        //从反引号之后开始读取
		//返回实际值
        string value;
        while(true){
            char c = readChar();
            if(c=='`')return value;
            value.push_back(c);
        }
    }
};
Token* ScriptReader::read(){
    if(cache){
        auto _c = cache;
        cache = nullptr;
        return _c;
    }
    auto token = doRead();
    if(!token)throwError("Unfinished input", true);
    return token;
}
Token* ScriptReader::preview(){
    if(!cache)cache = doRead();
    return cache;
}
Token* ScriptReader::doRead(){
    skipVoid();
    if(eof())return nullptr;
    char c = readChar();
    if(testChar(symchars, c))
        return readSymbol(c);
    else if(validWordStart(c))
        return readWord(c);
    else if('0'<=c && c<='9')
        return new Token(Token::NUM, readNum(c));
    else if(c=='\'')
        return new Token(Token::STR, readSQStr());
    else if(c=='"')return readStrTmpl();
    else if(c=='`')return new Token(Token::STR, readBQStr());
    else{
        d_log(c);
        throwError("unrecognized character");
    }
}
Token* ScriptReader::readStrTmpl(){
    std::vector<string> slist;
    std::vector<Token*> tlist;
    while(true){
        auto pair = readDQStr();
        slist.push_back(pair.first);
        if(pair.second)
            tlist.push_back(pair.second);
        else
            return new StrTmpl(slist, tlist);
    }
}
std::pair<string, Token*> ScriptReader::readDQStr(){
    string str;
    while(true){
        char c = readChar();
        if(c=='"')return {str, nullptr};
        if(c=='$'){
            char next = readChar();
            if(next=='{'){
                auto tl = readUntil('}');
                return {str, new Enclosure(Token::BRACE, tl)};
            }
            if(validWordStart(next)){
                return {str, readWord(next)};
            }
            throwError("Invalid char");
        }
        if(c=='\\')readEscape(str, true);
        else str.push_back(c);
    }
}
bool ScriptReader::skipComment(){
    //跳过单行注释和多行注释
    if(pos+1>=script.size() || script[pos]!='/')return false;

    if(script[pos+1]=='/'){
        forwardx(2);
        while(!eof() && script[pos]!='\n')forward();
        return true;
    }
    if(script[pos+1]=='*'){
        forwardx(2);
        while(true){
            if(eof())throwError("Unfinished comment", true);
            if(script[pos]=='*' && pos+1<script.size() && script[pos+1]=='/'){
                forwardx(2);
                return true;
            }
            forward();
        }
    }
    return false;
}

Expr* parsePrimaryTail(Expr*, TokensReader&);
Expr* parseExpr(TokensReader&);
FunExpr* parseFunc(TokensReader& reader);
Expr* parseBinExpr(TokensReader& reader, Expr* start);
Expr* parseObj(TokensReader& reader);
Stmts parseStatements(TokensReader& reader);
Block* parseBlockOrStatement(TokensReader& reader);
Declarable* parseDeclarable(TokensReader& reader);
DeclarationItem* parseDecItem(TokensReader& reader){
    Declarable* declarable = parseDeclarable(reader);
	Expr* defval = nullptr;
	bool auto_null = false;
	string next = reader.previewStr();
	if(next=="?"){
		reader.read();
		auto_null = true;
	}else if(next=="="){
		reader.read();
		defval = parseExpr(reader);
	}
	DeclarationItem* item = new DeclarationItem(declarable, defval); //todo: src
	if(auto_null)item->addDefault();
	return item;
}
DeclarationList* parseDecList(TokensReader& reader){
    std::deque<DeclarationItem*> items;
    while(true){
		items.push_back(parseDecItem(reader));
		if(reader.previewStr()==",")
			reader.read();
		else
			return new DeclarationList(items);
	}
}
DeclarationList* parseFlexDecList(TokensReader& reader){
    //可空，可尾随逗号，读完 reader。星号项只能在末尾，最多一个。
    std::deque<DeclarationItem*> items;
    std::string star;
    while(true){
        if(reader.end())return new DeclarationList(items, star);
        auto tok = reader.preview();
        if(tok && tok->str == "*"){
            reader.read();
            auto name = reader.read();
            if(!name->isValidVarname)throw unexpected(name->str, "<varname>");
            star = name->str;
            if(reader.end())return new DeclarationList(items, star);
            reader.assertStr(",");
            if(!reader.end())
                throw new JuaSyntaxError("Star parameter must be the last one", -1, -1, -1);
            return new DeclarationList(items, star);
        }
        items.push_back(parseDecItem(reader));
        if(reader.end())return new DeclarationList(items, star);
        reader.assertStr(",");
    }
}
Declarable* parseLeftObj(TokensReader& reader);
Declarable* parseDeclarable(TokensReader& reader){
    auto next = reader.read();
    if(next->isValidVarname)return new Varname(next->str);
    if(next->type == Token::BRACKET){
        auto cl = static_cast<Enclosure*>(next);
        return parseFlexDecList(cl->reader);
    }
    if(next->type == Token::BRACE){
        auto cl = static_cast<Enclosure*>(next);
        return parseLeftObj(cl->reader);
    }
    throw unexpected(next->str, "<declarable>");
}

Expr* parseCond(TokensReader& reader){
    //cond ::= '(' expr ')' | '!' '(' expr ')'，其中 if !(...) 是 if(!(...)) 的语法糖
    auto head = reader.read();
    if(head->type == Token::UNIOP && head->str == "!"){
        auto body = reader.read();
        if(body->type != Token::PAREN)throw unexpected(body->str, "!(...)");
        auto cl = static_cast<Enclosure*>(body);
        auto cond = parseExpr(cl->reader);
        cl->reader.assetEnd();
        return new UnitaryExpr(UniOper::not_, cond);
    }
    if(head->type!=Token::PAREN)throw unexpected(head->str, "(...)");
    auto cl = static_cast<Enclosure*>(head);
    auto cond = parseExpr(cl->reader);
    cl->reader.assetEnd();
    return cond;
}
FlexibleList* parseFlexExprList(TokensReader& reader, bool allowStar = true){
    //可空，可尾随逗号，读完 reader。星号项可以出现任意多个、任意位置。
    std::vector<FlexItem> items;
    while(true){
        if(reader.end())return new FlexibleList(items);
        auto tok = reader.preview();
        if(allowStar && tok && tok->str == "*"){
            reader.read();
            auto name = reader.read();
            if(!name->isValidVarname)throw unexpected(name->str, "<varname>");
            items.emplace_back(new StarExpr(new Varname(name->str)));
        }else{
            items.emplace_back(parseExpr(reader));
        }
        if(reader.end())return new FlexibleList(items);
        reader.assertStr(",");
    }
}
Expr* parsePrimary(TokensReader& reader){
    auto start = reader.read();
    switch (start->type){
    case Token::WORD:{
        if(start->isValidVarname)
            return parsePrimaryTail(new Varname(start->str), reader);
        if(start->str=="null")
            return parsePrimaryTail(Keyword::null, reader);
        if(start->str=="true")
            return parsePrimaryTail(Keyword::t, reader);
        if(start->str=="false")
            return parsePrimaryTail(Keyword::f, reader);
        if(start->str=="local")
            return parsePrimaryTail(Keyword::local, reader);
        if(start->str=="fun"){
            auto func = parseFunc(reader);
            return parsePrimaryTail(func, reader);
        }
        if(start->str=="if"){
            auto cond = parseCond(reader);
            auto expr = parseExpr(reader);
            reader.assertStr("else");
            auto elseExpr = parseExpr(reader);
            return new TernaryExpr(cond, expr, elseExpr);
        }
        throw unexpected(start->str, "<primary>");
    }
    case Token::NUM:{
        return parsePrimaryTail(LiteralNum::eval(start->str), reader);
    }
    case Token::STR:{
        return parsePrimaryTail(new LiteralStr(start->str), reader);
    }
    case Token::DQ_STR:{
        auto dqstr = static_cast<StrTmpl*>(start);
        std::vector<Expr*> exprs;
        for(auto token: dqstr->tokenList){
            if(token->isValidVarname){
                exprs.push_back(new Varname(token->str));
            }else if(token->type==Token::BRACE){
                auto cl = static_cast<Enclosure*>(token);
                exprs.push_back(parseExpr(cl->reader));
                cl->reader.assetEnd();
            }
        }
        return parsePrimaryTail(new Template(dqstr->strList, exprs), reader);
    }
    case Token::PAREN:{
        auto cl = static_cast<Enclosure*>(start);
        auto expr = parseExpr(cl->reader);
        cl->reader.assetEnd();
        return parsePrimaryTail(expr, reader);
    }
    case Token::BRACE:{
        auto cl = static_cast<Enclosure*>(start);
        auto expr = parseObj(cl->reader);
        return parsePrimaryTail(expr, reader);
    }
    case Token::BRACKET:{
        auto cl = static_cast<Enclosure*>(start);
        ArrayExpr* arr;
        if(cl->reader.end()){
            //注意不能写成 new ArrayExpr({})：那是把 nullptr 传给指针参数
            std::vector<Expr*> none;
            arr = new ArrayExpr(new FlexibleList(none));
        }else{
            auto list = parseFlexExprList(cl->reader);
            cl->reader.assetEnd();
            arr = new ArrayExpr(list);
        }
        return parsePrimaryTail(arr, reader);
    }
    case Token::UNIOP:{
        return new UnitaryExpr(uniOpers[start->str], parsePrimary(reader));
    }
    default:
        throw unexpected(start->str, "<primary>");
    }
}
// 尾随实参（字面字符串、块、函数体）只跟在可调用的形式上。
// 数字、字符串、对象、数组等字面量后面紧跟一个字符串，是两条语句，不是调用：
//   let n = 1
//   'abc':len()        -- 不能被解析成 1('abc'):len()
static bool isCallableForm(Expr* e){
    return dynamic_cast<Varname*>(e) != nullptr      // f 'x'
        || dynamic_cast<OptionalPropRef*>(e) != nullptr // a.b 'x'、a?.b 'x'
        || dynamic_cast<MethWrapper*>(e) != nullptr  // a:m 'x'
        || dynamic_cast<Subscription*>(e) != nullptr // a[0] 'x'
        || dynamic_cast<Call*>(e) != nullptr;        // f() 'x'
}
Expr* parsePrimaryTail(Expr* start, TokensReader& reader){
    auto next = reader.preview();
    if(!next)return start;
    switch (next->type){
        case Token::SEP:
            if(next->str=="."){ //属性引用
                reader.read();
                auto id = reader.read();
                if(id->type!=Token::WORD)throw unexpected(id->str, "<property name>");
                auto expr = new PropRef(start, id->str);
                return parsePrimaryTail(expr, reader);
            }else if(next->str=="?."){
                reader.read();
                auto id = reader.read();
                if(id->type!=Token::WORD)throw unexpected(id->str, "<property name>");
                auto expr = new OptionalPropRef(start, id->str);
                return parsePrimaryTail(expr, reader);
            }else if(next->str==":"){ //方法包装
                reader.read();
                auto name = reader.read();
                if(name->type!=Token::WORD)throw unexpected(name->str, "<method name>");
                auto wrapper = new MethWrapper(start, name->str);
                return parsePrimaryTail(wrapper, reader);
            }else if(next->str=="?:"){ //可选方法调用，必须带实参列表
                reader.read();
                auto name = reader.read();
                if(name->type!=Token::WORD)throw unexpected(name->str, "<method name>");
                auto argsTok = reader.preview();
                if(!argsTok || argsTok->type!=Token::PAREN)
                    throw unexpected(argsTok ? argsTok->str : "end of input", "(...)");
                reader.read();
                auto cl = static_cast<Enclosure*>(argsTok);
                auto args = parseFlexExprList(cl->reader);
                return parsePrimaryTail(new OptionalMethCall(start, name->str, args), reader);
            }
            return start;
        case Token::PAREN:{
            reader.read();
            auto cl = static_cast<Enclosure*>(next);
            auto funbody = reader.preview();
            if(funbody && funbody->type==Token::BRACE){
                //primary func_body：参数列表不能为空。无参的块实参请写成 f{...}
                if(cl->reader.end())
                    throw new JuaSyntaxError(
                        "Trailing block call requires a parameter list; write f{ ... } for a zero-parameter function",
                        -1, -1, -1);
                reader.read();
                auto params = parseDecList(cl->reader);
                cl->reader.assetEnd();
                auto cl2 = static_cast<Enclosure*>(funbody);
                auto stmts = parseStatements(cl2->reader);
                auto func = new FunExpr(params, stmts);
                auto args = new FlexibleList({func});
                return parsePrimaryTail(new Call(start, args), reader);
            }
            auto args = parseFlexExprList(cl->reader);
            return parsePrimaryTail(new Call(start, args), reader);
        }
        case Token::BRACKET:{
            reader.read();
            auto cl = static_cast<Enclosure*>(next);
			auto key = parseExpr(cl->reader);
			cl->reader.assetEnd();
			auto expr = new Subscription(start, key);
			return parsePrimaryTail(expr, reader);
        }
        case Token::BRACE:{
            if(!isCallableForm(start))return start;
            reader.read();
            auto cl = static_cast<Enclosure*>(next);
            auto stmts = parseStatements(cl->reader);
            auto decList = new DeclarationList({});
            auto func = new FunExpr(decList, stmts);
            auto args = new FlexibleList({func});
            auto call = new Call(start, args);
            return parsePrimaryTail(call, reader);
        }
        case Token::STR:{
            //尾随字符串实参：实参是“以该字面字符串开头的整个表达式”，
            //而不是只有那个字面量。否则 throw 'a' + b 会被解析成 (throw 'a') + b。
            if(!isCallableForm(start))return start;
            auto expr = parseExpr(reader);
            auto call = new Call(start, new FlexibleList({expr}));
            return parsePrimaryTail(call, reader);
        }
        case Token::DQ_STR:{
            //同上，适用于字符串模板：print "$x" / throw "bad: $why"
            if(!isCallableForm(start))return start;
            auto expr = parseExpr(reader);
            auto call = new Call(start, new FlexibleList({expr}));
            return parsePrimaryTail(call, reader);
        }
        default:
            return start;
    }
}
Expr* parseExpr(TokensReader& reader){
    //todo
    auto start = parsePrimary(reader);
    auto next = reader.preview();
    if(!next)return start;
    if(next->isBinop){
        return parseBinExpr(reader, start);
    }else if(next->str == "="){
        reader.read();
        auto left = dynamic_cast<LeftValue*>(start);
        if(!left)throw unexpected(next->str, "<left value>");
        return new Assignment(left, parseExpr(reader));
    }else if(assigners.contains(next->str)){
        reader.read();
        BinOper type = binOpers[next->str.substr(0, next->str.size()-1)];
        return new OperAssignment(type, start, parseExpr(reader));
    }
    return start;
}

Expr* parseBinExpr(TokensReader& reader, Expr* start){
    std::vector<Expr*> exprstack;
    std::vector<BinOper> operstack;

    exprstack.push_back(start);
    auto combineExpr = [&](int priority = 0) {
        while(!operstack.empty()) {
            BinOper oper = operstack.back();
            if(binOperPriority[oper] < priority) return;
            operstack.pop_back();
            Expr* right = exprstack.back(); exprstack.pop_back();
            Expr* left = exprstack.back(); exprstack.pop_back();
            exprstack.push_back(new BinaryExpr(oper, left, right));
        }
    };

    while(true){
        Token* next = reader.preview();
        if(!next || !next->isBinop) break;
        reader.read();
        auto oper = binOpers[next->str];
        combineExpr(binOperPriority[oper]);
        operstack.push_back(oper);
        Expr* pri = parsePrimary(reader);
        exprstack.push_back(pri);
    }
    combineExpr();
    return exprstack[0];
}
std::pair<Expr*, Expr*> parseProp(TokensReader& reader){
    //每条路径要么同时赋值，要么抛出；初始化只为消掉 -O2 下的 -Wmaybe-uninitialized
    Expr *key = nullptr, *val = nullptr;
	auto start = reader.read();
	if(start->type==Token::WORD){
		key = new LiteralStr(start->str);
		auto next = reader.preview();
		if(next && next->str=="="){
			reader.read();
			val = parseExpr(reader);
		}else if(next && next->type==Token::PAREN){
			val = parseFunc(reader);
		}else if(start->isValidVarname){
			val = new Varname(start->str);
		}else{
			throw new JuaSyntaxError("Invalid Varname", -1, -1, -1);
		}
	}else if(start->type==Token::BRACKET){
        auto cl = static_cast<Enclosure*>(start);
		key = parseExpr(cl->reader);
		cl->reader.assetEnd();
		auto next = reader.preview();
		if(!next)
			throw new JuaSyntaxError("Unfinished input", -1, -1, -1, true);
		if(next->str=="="){
			reader.read();
			val = parseExpr(reader);
		}else if(next->type==Token::PAREN){
			val = parseFunc(reader);
		}else{
			throw unexpected(next->str);
		}
	}
	return {key, val};
}
Expr* parseObj(TokensReader& reader){
    //读完 reader
	ObjExpr::Props entries;
	while(true){
		//此时刚开始读取或读完上一个逗号
		if(reader.end()){ //允许尾随逗号
			return new ObjExpr(entries);
		}
		entries.push_back(parseProp(reader));
		if(reader.end())
			return new ObjExpr(entries);
		reader.assertStr(",");
	}
}
FunExpr* parseFunc(TokensReader& reader){
    //从 Enclosure 开始读取
	auto _args = reader.read();
	if(_args->type != Token::PAREN)
		throw missing('(');
    auto args = static_cast<Enclosure*>(_args);
	auto decList = parseFlexDecList(args->reader);
	Stmts stmts;
	auto next = reader.read();
	if(next->type == Token::BRACE){
        auto cl = static_cast<Enclosure*>(next);
		stmts = parseStatements(cl->reader);
	}else if(next->str == "="){
		auto expr = parseExpr(reader);
		stmts = Stmts({new Return(expr)});
	}else{
		throw unexpected(next->str);
	}
	return new FunExpr(decList, stmts);
}
std::pair<Expr*, DeclarationItem*> parseLeftProp(TokensReader& reader){
    Expr* key;
    DeclarationItem* decItem;
	auto next = reader.read();
	if(next->type==Token::WORD){
		string name = next->str;
		key = new LiteralStr(name);
		next = reader.preview();
		if(next){
			if(next->str=="?"){
				reader.read();
				decItem = new DeclarationItem(new Varname(name), Keyword::null);
			}else if(next->str=="="){
				reader.read();
				decItem = new DeclarationItem(new Varname(name), parseExpr(reader));
			}else if(next->str=="as"){
				reader.read();
				decItem = parseDecItem(reader);
			}else{
				decItem = new DeclarationItem(new Varname(name));
			}
		}else{
			decItem = new DeclarationItem(new Varname(name));
		}
	}else if(next->type==Token::BRACKET){
        auto cl = static_cast<Enclosure*>(next);
		key = parseExpr(cl->reader);
		cl->reader.assetEnd();
		reader.assertStr("as");
		decItem = parseDecItem(reader);
	}else{
		throw unexpected(next->str);
	}
	return {key, decItem};
}
Declarable* parseLeftObj(TokensReader& reader){
    //不可空，允许尾随逗号
    //读完 reader
    LeftObj::Entries entries;
	while(true){
		if(reader.end()){
			if(!entries.size())
				throw new JuaError("LeftObj cannot be empty");
			return new LeftObj(entries);
		}
		entries.push_back(parseLeftProp(reader));
		if(reader.end())
			return new LeftObj(entries);
		reader.assertStr(",");
	}
}

Statement* parseStatement(TokensReader& reader){
    //若为空语句或读完，则返回 nullptr
    auto start = reader.preview();
    if(!start)return nullptr;
    if(start->str==";"){
        reader.read();
        return nullptr; //空语句
    }
    if(start->isKeyword){
        if(start->str=="return"){
            reader.read();
            if(reader.skipStr(";"))return new Return;
            auto expr = parseExpr(reader);
            reader.skipStr(";");
            return new Return(expr);
        }
        if(start->str=="break"){
            reader.read();
            reader.skipStr(";");
            return new Break;
        }
        if(start->str=="continue"){
            reader.read();
            reader.skipStr(";");
            return new Continue;
        }
        if(start->str=="let"){
            reader.read();
            auto list = parseDecList(reader);
            reader.skipStr(";");
            return new Declaration(list);
        }
        if(start->str=="fun"){
            reader.read();
            auto name = reader.read();
            if(!name->isValidVarname)
                throw new JuaSyntaxError("invalid function name", -1, -1, -1);
            auto func = parseFunc(reader);
            func->name = name->str; //traceback 里显示声明名
            auto assignment = new DeclarationItem(new Varname(name->str), func);
            return new Declaration(new DeclarationList({assignment}));
        }
        if(start->str=="if"){
            reader.read();
            auto cond = parseCond(reader);
            auto block = parseBlockOrStatement(reader);
            if(reader.skipStr("else")){
                auto elseBlock = parseBlockOrStatement(reader);
                return new IfStmt(cond, block, elseBlock);
            }
            return new IfStmt(cond, block, nullptr);
        }
        if(start->str=="switch"){
            reader.read();
            auto next = reader.read();
            if(next->type!=Token::PAREN)throw unexpected(next->str, "(...)");
            auto cl = static_cast<Enclosure*>(next);
            auto expr = parseExpr(cl->reader);
            cl->reader.assetEnd();
            std::vector<CaseBlock*> cases;
            Block* defaultBlock = nullptr;
            while(true){
                auto nextStr = reader.previewStr();
                if(nextStr=="case"){
                    reader.read();
                    auto next = reader.read();
                    if(next->type!=Token::PAREN)throw unexpected(next->str, "(...)");
                    auto cl = static_cast<Enclosure*>(next);
                    auto cond = parseFlexExprList(cl->reader, false); //case 不接受星号项
                    if(cond->items.empty())throw new JuaSyntaxError("Empty case condition", -1, -1, -1);
                    auto block = parseBlockOrStatement(reader);
                    cases.push_back(new CaseBlock(cond, block));
                }else if(nextStr=="else"){
                    reader.read();
                    defaultBlock = parseBlockOrStatement(reader);
                    break;
                }else{
                    break;
                }
            }
            if(cases.empty())
                throw new JuaSyntaxError("Switch statement must have at least one case", -1, -1, -1);
            return new SwitchStmt(expr, cases, defaultBlock);
        }
        if(start->str=="while"){
            reader.read();
            auto cond = parseCond(reader);
            auto block = parseBlockOrStatement(reader);
            return new WhileStmt(cond, block);
        }
        if(start->str=="for"){
            reader.read();
            auto next = reader.read();
            if(next->type!=Token::PAREN)throw unexpected(next->str, "(...)");
            auto cl = static_cast<Enclosure*>(next);
            auto declarable = parseDeclarable(cl->reader);
            cl->reader.assertStr("in");
            auto iterable = parseExpr(cl->reader);
            cl->reader.assetEnd();
            auto body = parseBlockOrStatement(reader);
            return new ForStmt(declarable, iterable, body);
        }
        //其余关键字（null / true / false / local）是关键字表达式，落到下面按表达式语句处理。
        //只有确实不能作为语句开头的关键字（else / case / as / in / is）才会在 parseExpr 里报错。
    }
    auto expr =  parseExpr(reader);
    return new ExprStatement(expr);
}
Stmts parseStatements(TokensReader& reader){
    Stmts stmts;
    while(true){
        if(reader.end())return stmts;
        auto stmt = parseStatement(reader);
        if(stmt)stmts.push_back(stmt);
    }
}
Block* parseBlockOrStatement(TokensReader& reader){
    auto next = reader.preview();
    if(!next)throw new JuaSyntaxError("Unfinished input", -1, -1, -1, true);
    if(next->type==Token::BRACE){
        auto cl = static_cast<Enclosure*>(reader.read());
        auto stmts = parseStatements(cl->reader);
        return new Block(stmts);
    }else{
        auto stmt = parseStatement(reader);
        if(!stmt)return new Block({}); //空语句
        return new Block({stmt});
    }
}

namespace Jua {
FunctionBody* parse(const string& script){
    //d_log("Parsing script:");
    //d_log(script);
    ScriptReader reader(script);
    auto stmts = parseStatements(reader);
    return new FunctionBody(stmts);
}
}