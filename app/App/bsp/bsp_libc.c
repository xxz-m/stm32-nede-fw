/** @file bsp_libc.c
 * @brief GCC newlib 的无堆适配；不允许库函数通过 sbrk 动态分配。
 */
#if defined(__GNUC__) && !defined(__clang__)
#include <stddef.h>
#include <errno.h>
/** @brief GCC无堆适配：始终返回分配失败并设置ENOMEM，禁止运行期动态扩堆。 */
void *_sbrk(ptrdiff_t increment)
{
    (void)increment;
    errno = ENOMEM;
    return (void *)-1;
}
#else
typedef int BspLibcNoHeap;
#endif
