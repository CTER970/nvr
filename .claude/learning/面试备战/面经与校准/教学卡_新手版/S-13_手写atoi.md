# S-13｜手写 atoi（字符串转整数）

> **卡头**：S-13｜LC8 字符串转换整数｜F2 库函数手写族｜批 B3｜Easy｜纯 C
> **实证**：CVTE N-07（原题：字符型元素转整型并打印）、CVTE HS-014
> **定位**：解析类代码的状态机雏形——跳空白 → 取符号 → 逐位累积 → 非数字即停，四段流水是协议拆包/命令行解析的微缩模型。

## 一、题目解析

- **输入**：C 字符串 `s`，标准 atoi 契约：跳过前导空白 → 可选一个正负号 → 连续数字 → 遇非数字截断。
- **输出**：转换后的 `int` 值。
- **约束确认**（写码前 30 秒口述）：
  1. 空串 / 开头全是非数字？→ 返回 0。
  2. `"12 3"`、`"12abc"`？→ 数字一停即截断，返回 12。
  3. 溢出怎么办？→ 标准 atoi 是未定义行为，面试主动声明：clamp 到 INT_MAX / INT_MIN。
- **一句话考什么**：分段解析的状态推进 + 乘十累积式 + 溢出意识。

## 二、解题思路

四个阶段严格串行，顺序不可交换——这就是状态机骨架：

```
[跳空白] --非空白--> [取符号] --数字--> [逐位累积] --非数字--> [返回]
 isspace 循环        至多一个 +/-    val = val*10 + (c-'0')
```

累积式是核心：数字从高位到低位来，每来一位，旧值整体 ×10 腾出个位，再拼上新数字。

溢出判断放"乘之前"：合法条件 `val*10+digit ≤ INT_MAX`，逆推成 `val ≤ (INT_MAX-digit)/10`——先除后比，避免左边先乘爆。

```
s = "  -42abc"
跳空白 → "-42abc"
取符号 sign=-1 → "42abc"
累积: val=4 → 4*10+2=42 → 遇 'a' 停
返回 sign*val = -42
```

**不变量**：每轮累积后 `val` 等于已消费数字串的数值且不超 INT_MAX；clamp 分支是它的边界延伸。

## 三、代码

### 面试清爽版

```c
#include <ctype.h>
#include <limits.h>

int my_atoi(const char *s)
{
    while (isspace((unsigned char)*s)) s++;
    int sign = 1;
    if (*s == '-' || *s == '+') { if (*s == '-') sign = -1; s++; }
    int val = 0;
    while (isdigit((unsigned char)*s)) {
        int d = *s - '0';
        if (val > (INT_MAX - d) / 10) return sign == 1 ? INT_MAX : INT_MIN;
        val = val * 10 + d;
        s++;
    }
    return sign * val;
}
```

### 新手教学版

```c
#include <ctype.h>
#include <limits.h>

int my_atoi(const char *s)
{
    while (isspace((unsigned char)*s)) s++;   // 阶段一：跳前导空白（传 unsigned char 防负索引 UB）

    int sign = 1;                              // 阶段二：符号至多一个；"12+3" 里的 + 走截断，不在这
    if (*s == '-' || *s == '+') { if (*s == '-') sign = -1; s++; }

    int val = 0;
    while (isdigit((unsigned char)*s)) {
        int d = *s - '0';
        // 溢出前置判断：再乘一次必爆就 clamp——绝不先乘后判（那是用溢出值检测溢出）
        if (val > (INT_MAX - d) / 10) return sign == 1 ? INT_MAX : INT_MIN;
        val = val * 10 + d;                   // 阶段三：旧值×10 腾个位，拼新数字
        s++;
    }
    return sign * val;                         // 阶段四：非数字自然退出，"123abc"→123
}
```

## 四、复杂度

- **时间 O(n)**：单遍扫描，每字符一次分类；最坏=平均。
- **空间 O(1)**（口径：辅助空间=val/sign/digit 三个标量；迭代状态机，无递归栈）。
- **口述模板**："单遍 O(n)：跳空白、取一个符号、逐位 ×10 累积、非数字截断；溢出用 (INT_MAX-d)/10 前置判断并 clamp——标准 atoi 溢出是 UB，工程上直接用 strtol。"

## 五、变式迁移

1. **十六进制转 int**：累积式换成 `val*16 + digit`，数字映射扩展 A–F；循环条件改成"字符在 0-9 / A-F / a-f 内"。
2. **区分 0 与解析失败**：开头就遇到非数字（且非符号）时返回错误码，别返回 0——否则 "0" 和 "abc" 分不出来。
3. **定长数字字段**：串口报文里数字占固定 N 位，把 while 改成计数循环即可，不看后面。
