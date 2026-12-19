# S-12｜手写 strlen / strcmp / strstr

> **卡头**：S-12｜嵌入式原创（无 LC 对应）｜库函数手写族｜批 B2｜P1｜纯 C
> **实证**：宇视 N-14（原题：手写 strcmp + 双向链表插入）、MTK B2-39 组题连撕
> **定位**：一个文件覆盖三题——三个函数三个契约坑：strlen 的"不含 '\0'"、strcmp 的"返回差值不是 ±1"、strstr 的回溯匹配。

## 一、题目解析

- **strlen**：输入 `const char *s`；输出长度（**不含 '\0'**）；空串返回 0。
- **strcmp**：输入两串；输出：相等 0，不等时返回**首个不等字符的无符号差值**（正负号表大小）——**不是固定 ±1**。
- **strstr**：输出 needle 在 haystack 中首次出现的指针，找不到返回 NULL；needle 为空串返回 haystack。
- **契约三问**（写码前口述）：都依赖 '\0' 结尾？→ 是。NULL？→ assert。返回语义？→ 见上各条。
- **一句话考什么**：终止条件与返回值语义的精确性——面试官专等你说 strcmp 返回 ±1。

## 二、解题思路

**strlen**：指针走到 '\0' 停，指针差即长度。

**strcmp**：两指针同走，循环条件是"当前字符相等且非 '\0'"——任一串到尾也参与比较（`'\0'` 与对方字符的差自动给出正确符号）。退出时返回差值，**差值**里同时带着大小关系和幅度信息。

**strstr 朴素版**：外层 i 扫 haystack 起点，内层逐位对 needle；不匹配则 i 回退到下一起点、j 归零（回溯是朴素版核心动作）。

```
haystack: a a b      needle: a b
i=0: a==a, a≠b → 回溯 i=1（不是 i=2！）
i=1: a==a, b==b → 命中，返回 &haystack[1]
```

**不变量**（strcmp）：每轮比较时，`a[0..k)` 与 `b[0..k)` 已证相等——首个不等处即当前位，差值即整体序关系。

## 三、代码

### 面试清爽版

```c
#include <assert.h>

size_t my_strlen(const char *s)
{
    assert(s);
    const char *p = s;
    while (*p) p++;
    return (size_t)(p - s);
}

int my_strcmp(const char *a, const char *b)
{
    assert(a && b);
    while (*a && *a == *b) { a++; b++; }
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

char *my_strstr(const char *hay, const char *needle)
{
    assert(hay && needle);
    if (!*needle) return (char *)hay;
    for (const char *i = hay; *i; i++) {
        const char *p = i, *q = needle;
        while (*p && *q && *p == *q) { p++; q++; }
        if (!*q) return (char *)i;
    }
    return NULL;
}
```

### 新手教学版

```c
size_t my_strlen(const char *s)
{
    assert(s);
    const char *p = s;
    while (*p) p++;              // '\0' 即停；空串走 0 步
    return (size_t)(p - s);      // 指针差=字符个数，仅同一数组内合法
}

int my_strcmp(const char *a, const char *b)
{
    assert(a && b);
    // 相等且未到尾才继续；退出=字符不等 或 同时到尾
    while (*a && *a == *b) { a++; b++; }
    // 先转 unsigned char 再转 int：返回差值，不是 ±1
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

char *my_strstr(const char *hay, const char *needle)
{
    assert(hay && needle);
    if (!*needle) return (char *)hay;     // 空模式串契约：返回 hay
    for (const char *i = hay; *i; i++) {  // i=本轮起点（不动它）
        const char *p = i, *q = needle;   // 工作指针独立，回溯靠 i++
        while (*p && *q && *p == *q) { p++; q++; }
        if (!*q) return (char *)i;        // needle 走完=全部对上
    }
    return NULL;
}
```

## 四、复杂度

- **时间**：strlen O(n)；strcmp O(min(m,n))；strstr 朴素版最坏 **O(m·n)**（如 "aaaa…b" 找 "aab"），平均远优。
- **空间 O(1)**（口径：三者辅助均为常数指针；朴素 strstr 的回溯不耗栈不耗数组）。
- **口述模板**："strlen 双指针差值 O(n)；strcmp 返回首个不等字符的无符号差值，不是 ±1；strstr 朴素 O(mn) 带回溯，KMP 用失败函数消回溯到 O(m+n)——现场写朴素版并说出 KMP 名字即可。"

## 五、变式迁移

1. **KMP（口述即可）**：预处理 next/失败函数记录"已匹配前缀的可复用长度"，失配时 i 不回退，O(m+n)。
2. **strcasestr**：strcmp 的 tolower 归一版，同一骨架。
3. **统计子串出现次数**：strstr 找到后指针 +1 继续扫，注意重叠计数（"aaa" 找 "aa" = 2 次）。
