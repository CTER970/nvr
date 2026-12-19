# S-11｜手写 memcpy / memmove（重叠处理）

> **卡头**：S-11｜嵌入式原创（无 LC 对应）｜库函数手写族｜批 B2｜P0 签到｜纯 C
> **实证**：CVTE N-06（原题，"写完要求换一种更高级写法"）、CVTE HS-014
> **定位**：写得出重叠处理 = 懂内存模型。memmove 的"先判重叠方向再选正/反路线"就是全部考点。

## 一、题目解析

- **输入**：`void *dst, const void *src, size_t n`（n 字节；不看 '\0'）。
- **输出**：返回 dst 原值；副作用为 n 字节复制。
- **契约三问**（写码前口述）：
  1. 看 '\0' 吗？→ 不看，只认长度 n（与 strcpy 的分界线）。
  2. 区域允许重叠吗？→ memcpy **不保证**（重叠即 UB）；memmove **保证正确**。
  3. 返回什么？→ dst 原值。
- **一句话考什么**：重叠方向判断——dst 在 src 后方重叠时，正向拷会先踩掉还没读的源字节。

## 二、解题思路

memcpy 正向逐字节拷即可（契约要求不重叠）。问题出在 dst 落在 `(src, src+n)` 内：

```
src:  [ A ][ B ][ C ][ D ]      （假设 dst 落在 src+1）
正向: 第1步 A→src+1，把 B 覆盖了！下一轮读到 A 不是 B
      结果 [ A ][ A ][ A ][ A ]  ← 数据污染
反向: 从尾部 D 开始：D→尾，C→…，最后 A→src+1
      写区永远追不上读区 → 安全
```

结论：dst ≤ src（或完全不相交）→ 正向；dst 落在 `(src, src+n)` 内 → 反向。memmove = memcpy + 这一层方向判断。**只需判 dst 相对 src 的位置**，因为重叠关系由"dst 与 [src, src+n)"唯一决定。

**不变量**：反向拷贝全程保持"写区恒在读区后方"（`d[n-1]` 与 `s[n-1]` 同步递减）——已写位置永不覆盖尚未读取的源字节。

## 三、代码

### 面试清爽版

```c
#include <assert.h>

void *memcpy(void *dst, const void *src, size_t n)
{
    assert(dst && src);
    unsigned char *d = dst;
    const unsigned char *s = src;
    while (n--) *d++ = *s++;
    return dst;
}

void *memmove(void *dst, const void *src, size_t n)
{
    assert(dst && src);
    unsigned char *d = dst;
    const unsigned char *s = src;
    if (d < s || d >= s + n) {
        while (n--) *d++ = *s++;
    } else {
        while (n--) d[n] = s[n];
    }
    return dst;
}
```

### 新手教学版

```c
void *memmove(void *dst, const void *src, size_t n)
{
    assert(dst && src);
    // void* 无类型宽度，必须转字节指针逐字节搬
    unsigned char *d = dst;
    const unsigned char *s = src;

    if (d < s || d >= s + n) {
        while (n--) *d++ = *s++;      // 不重叠 / dst 在 src 前：正向安全
    } else {
        while (n--) d[n] = s[n];     // dst 落在 src 区间内：反向拷，写区不追读区
    }
    return dst;
}
```

**高级写法（口述加分，CVTE N-06 现场要求）**：对齐后按 `unsigned long`（4/8 字节）为单位批量拷，尾段剩余不足字长的逐字节收尾——glibc 的快路径思路；现场手写逐字节版为主，这句说出口即加分。

## 四、复杂度

- **时间 O(n)**：每字节恰好一次读 + 一次写；方向判断 O(1)。
- **空间 O(1)**（口径：辅助仅两个字节指针；缓冲区属调用者空间）。
- **口述模板**："O(n) 单遍逐字节；重叠时 dst 在 (src,src+n) 内必须反向拷，否则踩掉未读源字节——memmove 就是先判方向再选路线的 memcpy；空间 O(1)。"

## 五、变式迁移

1. **为什么标准库要分 memcpy/memmove 两个函数？** → memcpy 可走 SIMD/字宽快路径不管重叠（性能），memmove 多一次判断（语义）——语义换性能。
2. **memcmp**：同族比较版——逐字节比，返回首个不等字节的差值（同 strcmp 口径）。
3. **数组原地右移 k 位**：本质就是"带重叠的 memmove"——尾部 k 段必须反向先拷，否则污染。
