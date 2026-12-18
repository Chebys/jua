官方实现（juacpp）
=====

这是 Jua 的官方实现。本文档写给**使用者**：怎么用，以及规范留给实现决定的地方本实现选了什么。

语言本身的定义在 [`draft/`](../draft/)。

## 用法

### 运行模块

```powershell
jua.exe [--strict | --no-strict] <module>   # 模块名不带 .jua
```

退出码：0 成功，1 失败，2 用法错误。模块在当前工作目录下按 `<名>.jua` 查找。

### 严格模式

省略开关时：运行模块默认严格，REPL 默认非严格；`--strict` / `--no-strict` 显式指定。

* 严格模式：给未声明的变量赋值会报错（ReferenceError）。
* 非严格模式：给未声明的变量赋值会在全局作用域上创建该变量。

读取未声明的变量在两种模式下都报错。

### REPL

```powershell
jua.exe
```

* 语句完整就执行，不依赖分号：每次读入后尝试解析，解析器在输入末尾报「未完成」时继续读。
* 提示符 `>>> `（新语句）与 `... `（续行）。
* 单个表达式语句会在执行后把值写出来，前加 `> ` 以便与 `print` 的输出区分（包括 `null`）。
* 在终端上，提示符与回显前缀带颜色（`>>> `/`... ` 青、`> ` 灰，错误与回溯淡红）；管道/重定向或设置了 `NO_COLOR` 时不着色。
* `exit` 退出，`Ctrl+D`（Windows 上 `Ctrl+Z` 回车）也可以；管道输入同样可用。

```
> let o = {
...     a = 1,
...     b = 2
... }
> print(o.a + o.b)
3
```

## 数值

* 数字用 `double`：整数在 ±2^53 内精确，超出后丢失精度。
* 这与[数字转字符串](../draft/抽象操作.md#数字转字符串)的规则配合，例如 `123456789012345678901` 会打印成 `123456789012345680000`。

## 字符串与编码

* 字符串按 **UTF-8** 处理：源文件里的非 ascii 字符按 utf8 写入字节串，标准输出也按 utf8 输出。
* 内置函数只按字节操作（`String.byte`、`String.slice` 等以字节为下标），不假设 utf8 边界。
* 非 ascii 空白符不算空白符。

## 属性顺序

* 键的顺序不确定，也不保证两次遍历一致。

## Object.id

* 返回从 1 开始的整数，在第一次取用时分配。
* 因此 id 不反映创建顺序，也不保证连续；对象被回收后 id 不复用。

## print

* 值怎么变成文本由宿主决定。本实现：没有 `toString` 元方法的对象显示其键（如 `{a, b}`），其余值用 ToString。

## require 与内置模块

* 内置模块：`math`、`json`、`date`、`regex`。
* 非标准模块：`fs`（见下节）。
* 其余模块在当前工作目录下查找 `<模块名>.jua`；找不到时报「未找到模块：<名>」。
* 尚未实现的非标准模块：`unicode`、`http`、`base64`、`cli`。

## fs（非标准模块）

文件系统访问。只有同步接口，一律按字节串处理；路径按 UTF-8 解释，相对路径以当前工作目录为基准。

### 整文件

| 函数 | 说明 |
|---|---|
| `fs.read(path)` | 读整个文件，返回字节串 |
| `fs.readAsBuffer(path)` | 读整个文件，返回 `Buffer` |
| `fs.write(path, data)` | 覆盖写入，返回 null |
| `fs.append(path, data)` | 追加，返回 null |
| `fs.exists(path)` | 布尔 |
| `fs.stat(path)` | `{type, size, mtime}` 或 null；type 为 `file`/`directory`/`other`，mtime 是毫秒 |
| `fs.list(dir, withType=false)` | 目录项；`withType` 为真时每项是 `{name, type}` |
| `fs.mkdir(path, recursive=false)` | 创建目录；默认只建一级、已存在报错 |
| `fs.remove(path, recursive=false)` | 删除；默认只删文件或空目录 |
| `fs.rename(from, to)` | 改名或移动 |

`data` 可以是字符串或 `Buffer`。

### 文件对象

`fs.open(path, mode='r')` 返回 `fs.File` 实例（`fs.File(path, mode)` 等价）。模式：`r`、`w`、`a`、`r+`、`w+`、`a+`。

| 成员 | 说明 |
|---|---|
| `path` / `mode` / `closed` | 打开时的路径、模式与关闭状态 |
| `read(n?)` | 读至多 n 字节；省略 n 读到末尾，EOF 返回空串 |
| `readAsBuffer(n?)` | 同上，但返回 `Buffer` |
| `write(data)` | 写入并返回字节数 |
| `seek(offset, whence='set')` | whence 取 `set`/`cur`/`end`，返回新位置 |
| `tell()` / `size()` | 当前位置 / 文件字节数 |
| `flush()` / `close()` | 刷新缓冲 / 关闭（可重复调用） |

关闭后读、写、定位报错。忘记关闭时，对象被回收时由析构函数关闭。

### 错误

类型不符报 `TypeError`；打不开、权限不足、对已关闭文件操作等报 `Error`，消息形如 `fs: read a.txt: No such file or directory`。`exists` 与 `stat` 不因「不存在」抛错。

## 错误

* 错误是 `Error` 的实例，内置错误按类区分：`TypeError`、`RangeError`、`ReferenceError`、`SyntaxError`。
* 每个错误带 `message`、`name` 与 `traceback`（帧数组，最内层在前）。
* 未捕获时按 `Name: message` 打印，随后逐帧打印调用链。
