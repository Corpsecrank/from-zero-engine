/* A stand-in for Metal's standard library, so ./build.sh test can put every stage's MSL (msl.c)
   through clang as C++: syntax and types, as strict as Metal where it matters (one type through
   min and max, no .z on a float2, no reference to a vector's component). Apple's own compiler runs
   only on Apple's systems; this is a development check, never part of the engine. The bodies
   only have to type-check, so they compute nothing. */
#include <type_traits>

#define device
#define constant
#define thread
#define threadgroup
#define vertex
#define fragment
#define kernel

namespace metal {

typedef unsigned int uint;
template <typename T, int N> struct vec;
template <typename U> constexpr int components(U) { return 1; }
template <typename U, int M> constexpr int components(vec<U, M>) { return M; }

#define SWIZZLE_GET(name, k, top, ...) \
    auto get_##name() const { static_assert(top < N, "no such component"); return pick<k>(__VA_ARGS__); }
#define SWIZZLE(name, k, top, ...) SWIZZLE_GET(name, k, top, __VA_ARGS__) \
    void put_##name(typename std::conditional<k == 1, T, vec<T, k>>::type v) { static_assert(top < N, "no such component"); place<k>(v, __VA_ARGS__); } \
    __declspec(property(get = get_##name, put = put_##name)) typename std::conditional<k == 1, T, vec<T, k>>::type name;
#define SWIZZLE_READ(name, k, top, ...) SWIZZLE_GET(name, k, top, __VA_ARGS__) \
    __declspec(property(get = get_##name)) vec<T, k> name;

template <typename T, int N> struct vec {
    T c[N];
    vec() = default;
    template <typename U, typename = typename std::enable_if<std::is_arithmetic<U>::value>::type> explicit vec(U s) { for (int i = 0; i < N; i++) c[i] = T(s); }
    template <typename U> explicit vec(vec<U, N> v) { for (int i = 0; i < N; i++) c[i] = T(v.c[i]); }
    template <typename A, typename B, typename... R> vec(A a, B b, R... r) {
        static_assert(components(A()) + components(B()) + (0 + ... + components(R())) == N, "wrong number of components");
        int i = 0;
        fill(i, a), fill(i, b), (fill(i, r), ...);
    }
    template <typename U> void fill(int &i, U s) { c[i++] = T(s); }
    template <typename U, int M> void fill(int &i, vec<U, M> v) { for (int k = 0; k < M; k++) c[i++] = T(v.c[k]); }
    template <int K, typename... I> typename std::conditional<K == 1, T, vec<T, K>>::type pick(I... i) const {
        if constexpr (K == 1) return c[(0 + ... + i)];
        else return vec<T, K>(c[i]...);
    }
    template <int K, typename V, typename... I> void place(V v, I... i) {
        if constexpr (K == 1) c[(0 + ... + i)] = v;
        else { int k = 0; ((c[i] = v.c[k++]), ...); }
    }
    T &operator[](int i) { return c[i]; }
    T operator[](int i) const { return c[i]; }
    SWIZZLE(x, 1, 0, 0) SWIZZLE(y, 1, 1, 1) SWIZZLE(z, 1, 2, 2) SWIZZLE(w, 1, 3, 3) SWIZZLE_READ(xx, 2, 0, 0,0) SWIZZLE(xy, 2, 1, 0,1)
    SWIZZLE(xz, 2, 2, 0,2) SWIZZLE(xw, 2, 3, 0,3) SWIZZLE(yx, 2, 1, 1,0) SWIZZLE_READ(yy, 2, 1, 1,1) SWIZZLE(yz, 2, 2, 1,2) SWIZZLE(yw, 2, 3, 1,3)
    SWIZZLE(zx, 2, 2, 2,0) SWIZZLE(zy, 2, 2, 2,1) SWIZZLE_READ(zz, 2, 2, 2,2) SWIZZLE(zw, 2, 3, 2,3) SWIZZLE(wx, 2, 3, 3,0) SWIZZLE(wy, 2, 3, 3,1)
    SWIZZLE(wz, 2, 3, 3,2) SWIZZLE_READ(ww, 2, 3, 3,3) SWIZZLE_READ(xxx, 3, 0, 0,0,0) SWIZZLE_READ(xxy, 3, 1, 0,0,1) SWIZZLE_READ(xxz, 3, 2, 0,0,2) SWIZZLE_READ(xxw, 3, 3, 0,0,3)
    SWIZZLE_READ(xyx, 3, 1, 0,1,0) SWIZZLE_READ(xyy, 3, 1, 0,1,1) SWIZZLE(xyz, 3, 2, 0,1,2) SWIZZLE(xyw, 3, 3, 0,1,3) SWIZZLE_READ(xzx, 3, 2, 0,2,0) SWIZZLE(xzy, 3, 2, 0,2,1)
    SWIZZLE_READ(xzz, 3, 2, 0,2,2) SWIZZLE(xzw, 3, 3, 0,2,3) SWIZZLE_READ(xwx, 3, 3, 0,3,0) SWIZZLE(xwy, 3, 3, 0,3,1) SWIZZLE(xwz, 3, 3, 0,3,2) SWIZZLE_READ(xww, 3, 3, 0,3,3)
    SWIZZLE_READ(yxx, 3, 1, 1,0,0) SWIZZLE_READ(yxy, 3, 1, 1,0,1) SWIZZLE(yxz, 3, 2, 1,0,2) SWIZZLE(yxw, 3, 3, 1,0,3) SWIZZLE_READ(yyx, 3, 1, 1,1,0) SWIZZLE_READ(yyy, 3, 1, 1,1,1)
    SWIZZLE_READ(yyz, 3, 2, 1,1,2) SWIZZLE_READ(yyw, 3, 3, 1,1,3) SWIZZLE(yzx, 3, 2, 1,2,0) SWIZZLE_READ(yzy, 3, 2, 1,2,1) SWIZZLE_READ(yzz, 3, 2, 1,2,2) SWIZZLE(yzw, 3, 3, 1,2,3)
    SWIZZLE(ywx, 3, 3, 1,3,0) SWIZZLE_READ(ywy, 3, 3, 1,3,1) SWIZZLE(ywz, 3, 3, 1,3,2) SWIZZLE_READ(yww, 3, 3, 1,3,3) SWIZZLE_READ(zxx, 3, 2, 2,0,0) SWIZZLE(zxy, 3, 2, 2,0,1)
    SWIZZLE_READ(zxz, 3, 2, 2,0,2) SWIZZLE(zxw, 3, 3, 2,0,3) SWIZZLE(zyx, 3, 2, 2,1,0) SWIZZLE_READ(zyy, 3, 2, 2,1,1) SWIZZLE_READ(zyz, 3, 2, 2,1,2) SWIZZLE(zyw, 3, 3, 2,1,3)
    SWIZZLE_READ(zzx, 3, 2, 2,2,0) SWIZZLE_READ(zzy, 3, 2, 2,2,1) SWIZZLE_READ(zzz, 3, 2, 2,2,2) SWIZZLE_READ(zzw, 3, 3, 2,2,3) SWIZZLE(zwx, 3, 3, 2,3,0) SWIZZLE(zwy, 3, 3, 2,3,1)
    SWIZZLE_READ(zwz, 3, 3, 2,3,2) SWIZZLE_READ(zww, 3, 3, 2,3,3) SWIZZLE_READ(wxx, 3, 3, 3,0,0) SWIZZLE(wxy, 3, 3, 3,0,1) SWIZZLE(wxz, 3, 3, 3,0,2) SWIZZLE_READ(wxw, 3, 3, 3,0,3)
    SWIZZLE(wyx, 3, 3, 3,1,0) SWIZZLE_READ(wyy, 3, 3, 3,1,1) SWIZZLE(wyz, 3, 3, 3,1,2) SWIZZLE_READ(wyw, 3, 3, 3,1,3) SWIZZLE(wzx, 3, 3, 3,2,0) SWIZZLE(wzy, 3, 3, 3,2,1)
    SWIZZLE_READ(wzz, 3, 3, 3,2,2) SWIZZLE_READ(wzw, 3, 3, 3,2,3) SWIZZLE_READ(wwx, 3, 3, 3,3,0) SWIZZLE_READ(wwy, 3, 3, 3,3,1) SWIZZLE_READ(wwz, 3, 3, 3,3,2) SWIZZLE_READ(www, 3, 3, 3,3,3)
    SWIZZLE_READ(xxxx, 4, 0, 0,0,0,0) SWIZZLE_READ(xxxy, 4, 1, 0,0,0,1) SWIZZLE_READ(xxxz, 4, 2, 0,0,0,2) SWIZZLE_READ(xxxw, 4, 3, 0,0,0,3) SWIZZLE_READ(xxyx, 4, 1, 0,0,1,0) SWIZZLE_READ(xxyy, 4, 1, 0,0,1,1)
    SWIZZLE_READ(xxyz, 4, 2, 0,0,1,2) SWIZZLE_READ(xxyw, 4, 3, 0,0,1,3) SWIZZLE_READ(xxzx, 4, 2, 0,0,2,0) SWIZZLE_READ(xxzy, 4, 2, 0,0,2,1) SWIZZLE_READ(xxzz, 4, 2, 0,0,2,2) SWIZZLE_READ(xxzw, 4, 3, 0,0,2,3)
    SWIZZLE_READ(xxwx, 4, 3, 0,0,3,0) SWIZZLE_READ(xxwy, 4, 3, 0,0,3,1) SWIZZLE_READ(xxwz, 4, 3, 0,0,3,2) SWIZZLE_READ(xxww, 4, 3, 0,0,3,3) SWIZZLE_READ(xyxx, 4, 1, 0,1,0,0) SWIZZLE_READ(xyxy, 4, 1, 0,1,0,1)
    SWIZZLE_READ(xyxz, 4, 2, 0,1,0,2) SWIZZLE_READ(xyxw, 4, 3, 0,1,0,3) SWIZZLE_READ(xyyx, 4, 1, 0,1,1,0) SWIZZLE_READ(xyyy, 4, 1, 0,1,1,1) SWIZZLE_READ(xyyz, 4, 2, 0,1,1,2) SWIZZLE_READ(xyyw, 4, 3, 0,1,1,3)
    SWIZZLE_READ(xyzx, 4, 2, 0,1,2,0) SWIZZLE_READ(xyzy, 4, 2, 0,1,2,1) SWIZZLE_READ(xyzz, 4, 2, 0,1,2,2) SWIZZLE(xyzw, 4, 3, 0,1,2,3) SWIZZLE_READ(xywx, 4, 3, 0,1,3,0) SWIZZLE_READ(xywy, 4, 3, 0,1,3,1)
    SWIZZLE(xywz, 4, 3, 0,1,3,2) SWIZZLE_READ(xyww, 4, 3, 0,1,3,3) SWIZZLE_READ(xzxx, 4, 2, 0,2,0,0) SWIZZLE_READ(xzxy, 4, 2, 0,2,0,1) SWIZZLE_READ(xzxz, 4, 2, 0,2,0,2) SWIZZLE_READ(xzxw, 4, 3, 0,2,0,3)
    SWIZZLE_READ(xzyx, 4, 2, 0,2,1,0) SWIZZLE_READ(xzyy, 4, 2, 0,2,1,1) SWIZZLE_READ(xzyz, 4, 2, 0,2,1,2) SWIZZLE(xzyw, 4, 3, 0,2,1,3) SWIZZLE_READ(xzzx, 4, 2, 0,2,2,0) SWIZZLE_READ(xzzy, 4, 2, 0,2,2,1)
    SWIZZLE_READ(xzzz, 4, 2, 0,2,2,2) SWIZZLE_READ(xzzw, 4, 3, 0,2,2,3) SWIZZLE_READ(xzwx, 4, 3, 0,2,3,0) SWIZZLE(xzwy, 4, 3, 0,2,3,1) SWIZZLE_READ(xzwz, 4, 3, 0,2,3,2) SWIZZLE_READ(xzww, 4, 3, 0,2,3,3)
    SWIZZLE_READ(xwxx, 4, 3, 0,3,0,0) SWIZZLE_READ(xwxy, 4, 3, 0,3,0,1) SWIZZLE_READ(xwxz, 4, 3, 0,3,0,2) SWIZZLE_READ(xwxw, 4, 3, 0,3,0,3) SWIZZLE_READ(xwyx, 4, 3, 0,3,1,0) SWIZZLE_READ(xwyy, 4, 3, 0,3,1,1)
    SWIZZLE(xwyz, 4, 3, 0,3,1,2) SWIZZLE_READ(xwyw, 4, 3, 0,3,1,3) SWIZZLE_READ(xwzx, 4, 3, 0,3,2,0) SWIZZLE(xwzy, 4, 3, 0,3,2,1) SWIZZLE_READ(xwzz, 4, 3, 0,3,2,2) SWIZZLE_READ(xwzw, 4, 3, 0,3,2,3)
    SWIZZLE_READ(xwwx, 4, 3, 0,3,3,0) SWIZZLE_READ(xwwy, 4, 3, 0,3,3,1) SWIZZLE_READ(xwwz, 4, 3, 0,3,3,2) SWIZZLE_READ(xwww, 4, 3, 0,3,3,3) SWIZZLE_READ(yxxx, 4, 1, 1,0,0,0) SWIZZLE_READ(yxxy, 4, 1, 1,0,0,1)
    SWIZZLE_READ(yxxz, 4, 2, 1,0,0,2) SWIZZLE_READ(yxxw, 4, 3, 1,0,0,3) SWIZZLE_READ(yxyx, 4, 1, 1,0,1,0) SWIZZLE_READ(yxyy, 4, 1, 1,0,1,1) SWIZZLE_READ(yxyz, 4, 2, 1,0,1,2) SWIZZLE_READ(yxyw, 4, 3, 1,0,1,3)
    SWIZZLE_READ(yxzx, 4, 2, 1,0,2,0) SWIZZLE_READ(yxzy, 4, 2, 1,0,2,1) SWIZZLE_READ(yxzz, 4, 2, 1,0,2,2) SWIZZLE(yxzw, 4, 3, 1,0,2,3) SWIZZLE_READ(yxwx, 4, 3, 1,0,3,0) SWIZZLE_READ(yxwy, 4, 3, 1,0,3,1)
    SWIZZLE(yxwz, 4, 3, 1,0,3,2) SWIZZLE_READ(yxww, 4, 3, 1,0,3,3) SWIZZLE_READ(yyxx, 4, 1, 1,1,0,0) SWIZZLE_READ(yyxy, 4, 1, 1,1,0,1) SWIZZLE_READ(yyxz, 4, 2, 1,1,0,2) SWIZZLE_READ(yyxw, 4, 3, 1,1,0,3)
    SWIZZLE_READ(yyyx, 4, 1, 1,1,1,0) SWIZZLE_READ(yyyy, 4, 1, 1,1,1,1) SWIZZLE_READ(yyyz, 4, 2, 1,1,1,2) SWIZZLE_READ(yyyw, 4, 3, 1,1,1,3) SWIZZLE_READ(yyzx, 4, 2, 1,1,2,0) SWIZZLE_READ(yyzy, 4, 2, 1,1,2,1)
    SWIZZLE_READ(yyzz, 4, 2, 1,1,2,2) SWIZZLE_READ(yyzw, 4, 3, 1,1,2,3) SWIZZLE_READ(yywx, 4, 3, 1,1,3,0) SWIZZLE_READ(yywy, 4, 3, 1,1,3,1) SWIZZLE_READ(yywz, 4, 3, 1,1,3,2) SWIZZLE_READ(yyww, 4, 3, 1,1,3,3)
    SWIZZLE_READ(yzxx, 4, 2, 1,2,0,0) SWIZZLE_READ(yzxy, 4, 2, 1,2,0,1) SWIZZLE_READ(yzxz, 4, 2, 1,2,0,2) SWIZZLE(yzxw, 4, 3, 1,2,0,3) SWIZZLE_READ(yzyx, 4, 2, 1,2,1,0) SWIZZLE_READ(yzyy, 4, 2, 1,2,1,1)
    SWIZZLE_READ(yzyz, 4, 2, 1,2,1,2) SWIZZLE_READ(yzyw, 4, 3, 1,2,1,3) SWIZZLE_READ(yzzx, 4, 2, 1,2,2,0) SWIZZLE_READ(yzzy, 4, 2, 1,2,2,1) SWIZZLE_READ(yzzz, 4, 2, 1,2,2,2) SWIZZLE_READ(yzzw, 4, 3, 1,2,2,3)
    SWIZZLE(yzwx, 4, 3, 1,2,3,0) SWIZZLE_READ(yzwy, 4, 3, 1,2,3,1) SWIZZLE_READ(yzwz, 4, 3, 1,2,3,2) SWIZZLE_READ(yzww, 4, 3, 1,2,3,3) SWIZZLE_READ(ywxx, 4, 3, 1,3,0,0) SWIZZLE_READ(ywxy, 4, 3, 1,3,0,1)
    SWIZZLE(ywxz, 4, 3, 1,3,0,2) SWIZZLE_READ(ywxw, 4, 3, 1,3,0,3) SWIZZLE_READ(ywyx, 4, 3, 1,3,1,0) SWIZZLE_READ(ywyy, 4, 3, 1,3,1,1) SWIZZLE_READ(ywyz, 4, 3, 1,3,1,2) SWIZZLE_READ(ywyw, 4, 3, 1,3,1,3)
    SWIZZLE(ywzx, 4, 3, 1,3,2,0) SWIZZLE_READ(ywzy, 4, 3, 1,3,2,1) SWIZZLE_READ(ywzz, 4, 3, 1,3,2,2) SWIZZLE_READ(ywzw, 4, 3, 1,3,2,3) SWIZZLE_READ(ywwx, 4, 3, 1,3,3,0) SWIZZLE_READ(ywwy, 4, 3, 1,3,3,1)
    SWIZZLE_READ(ywwz, 4, 3, 1,3,3,2) SWIZZLE_READ(ywww, 4, 3, 1,3,3,3) SWIZZLE_READ(zxxx, 4, 2, 2,0,0,0) SWIZZLE_READ(zxxy, 4, 2, 2,0,0,1) SWIZZLE_READ(zxxz, 4, 2, 2,0,0,2) SWIZZLE_READ(zxxw, 4, 3, 2,0,0,3)
    SWIZZLE_READ(zxyx, 4, 2, 2,0,1,0) SWIZZLE_READ(zxyy, 4, 2, 2,0,1,1) SWIZZLE_READ(zxyz, 4, 2, 2,0,1,2) SWIZZLE(zxyw, 4, 3, 2,0,1,3) SWIZZLE_READ(zxzx, 4, 2, 2,0,2,0) SWIZZLE_READ(zxzy, 4, 2, 2,0,2,1)
    SWIZZLE_READ(zxzz, 4, 2, 2,0,2,2) SWIZZLE_READ(zxzw, 4, 3, 2,0,2,3) SWIZZLE_READ(zxwx, 4, 3, 2,0,3,0) SWIZZLE(zxwy, 4, 3, 2,0,3,1) SWIZZLE_READ(zxwz, 4, 3, 2,0,3,2) SWIZZLE_READ(zxww, 4, 3, 2,0,3,3)
    SWIZZLE_READ(zyxx, 4, 2, 2,1,0,0) SWIZZLE_READ(zyxy, 4, 2, 2,1,0,1) SWIZZLE_READ(zyxz, 4, 2, 2,1,0,2) SWIZZLE(zyxw, 4, 3, 2,1,0,3) SWIZZLE_READ(zyyx, 4, 2, 2,1,1,0) SWIZZLE_READ(zyyy, 4, 2, 2,1,1,1)
    SWIZZLE_READ(zyyz, 4, 2, 2,1,1,2) SWIZZLE_READ(zyyw, 4, 3, 2,1,1,3) SWIZZLE_READ(zyzx, 4, 2, 2,1,2,0) SWIZZLE_READ(zyzy, 4, 2, 2,1,2,1) SWIZZLE_READ(zyzz, 4, 2, 2,1,2,2) SWIZZLE_READ(zyzw, 4, 3, 2,1,2,3)
    SWIZZLE(zywx, 4, 3, 2,1,3,0) SWIZZLE_READ(zywy, 4, 3, 2,1,3,1) SWIZZLE_READ(zywz, 4, 3, 2,1,3,2) SWIZZLE_READ(zyww, 4, 3, 2,1,3,3) SWIZZLE_READ(zzxx, 4, 2, 2,2,0,0) SWIZZLE_READ(zzxy, 4, 2, 2,2,0,1)
    SWIZZLE_READ(zzxz, 4, 2, 2,2,0,2) SWIZZLE_READ(zzxw, 4, 3, 2,2,0,3) SWIZZLE_READ(zzyx, 4, 2, 2,2,1,0) SWIZZLE_READ(zzyy, 4, 2, 2,2,1,1) SWIZZLE_READ(zzyz, 4, 2, 2,2,1,2) SWIZZLE_READ(zzyw, 4, 3, 2,2,1,3)
    SWIZZLE_READ(zzzx, 4, 2, 2,2,2,0) SWIZZLE_READ(zzzy, 4, 2, 2,2,2,1) SWIZZLE_READ(zzzz, 4, 2, 2,2,2,2) SWIZZLE_READ(zzzw, 4, 3, 2,2,2,3) SWIZZLE_READ(zzwx, 4, 3, 2,2,3,0) SWIZZLE_READ(zzwy, 4, 3, 2,2,3,1)
    SWIZZLE_READ(zzwz, 4, 3, 2,2,3,2) SWIZZLE_READ(zzww, 4, 3, 2,2,3,3) SWIZZLE_READ(zwxx, 4, 3, 2,3,0,0) SWIZZLE(zwxy, 4, 3, 2,3,0,1) SWIZZLE_READ(zwxz, 4, 3, 2,3,0,2) SWIZZLE_READ(zwxw, 4, 3, 2,3,0,3)
    SWIZZLE(zwyx, 4, 3, 2,3,1,0) SWIZZLE_READ(zwyy, 4, 3, 2,3,1,1) SWIZZLE_READ(zwyz, 4, 3, 2,3,1,2) SWIZZLE_READ(zwyw, 4, 3, 2,3,1,3) SWIZZLE_READ(zwzx, 4, 3, 2,3,2,0) SWIZZLE_READ(zwzy, 4, 3, 2,3,2,1)
    SWIZZLE_READ(zwzz, 4, 3, 2,3,2,2) SWIZZLE_READ(zwzw, 4, 3, 2,3,2,3) SWIZZLE_READ(zwwx, 4, 3, 2,3,3,0) SWIZZLE_READ(zwwy, 4, 3, 2,3,3,1) SWIZZLE_READ(zwwz, 4, 3, 2,3,3,2) SWIZZLE_READ(zwww, 4, 3, 2,3,3,3)
    SWIZZLE_READ(wxxx, 4, 3, 3,0,0,0) SWIZZLE_READ(wxxy, 4, 3, 3,0,0,1) SWIZZLE_READ(wxxz, 4, 3, 3,0,0,2) SWIZZLE_READ(wxxw, 4, 3, 3,0,0,3) SWIZZLE_READ(wxyx, 4, 3, 3,0,1,0) SWIZZLE_READ(wxyy, 4, 3, 3,0,1,1)
    SWIZZLE(wxyz, 4, 3, 3,0,1,2) SWIZZLE_READ(wxyw, 4, 3, 3,0,1,3) SWIZZLE_READ(wxzx, 4, 3, 3,0,2,0) SWIZZLE(wxzy, 4, 3, 3,0,2,1) SWIZZLE_READ(wxzz, 4, 3, 3,0,2,2) SWIZZLE_READ(wxzw, 4, 3, 3,0,2,3)
    SWIZZLE_READ(wxwx, 4, 3, 3,0,3,0) SWIZZLE_READ(wxwy, 4, 3, 3,0,3,1) SWIZZLE_READ(wxwz, 4, 3, 3,0,3,2) SWIZZLE_READ(wxww, 4, 3, 3,0,3,3) SWIZZLE_READ(wyxx, 4, 3, 3,1,0,0) SWIZZLE_READ(wyxy, 4, 3, 3,1,0,1)
    SWIZZLE(wyxz, 4, 3, 3,1,0,2) SWIZZLE_READ(wyxw, 4, 3, 3,1,0,3) SWIZZLE_READ(wyyx, 4, 3, 3,1,1,0) SWIZZLE_READ(wyyy, 4, 3, 3,1,1,1) SWIZZLE_READ(wyyz, 4, 3, 3,1,1,2) SWIZZLE_READ(wyyw, 4, 3, 3,1,1,3)
    SWIZZLE(wyzx, 4, 3, 3,1,2,0) SWIZZLE_READ(wyzy, 4, 3, 3,1,2,1) SWIZZLE_READ(wyzz, 4, 3, 3,1,2,2) SWIZZLE_READ(wyzw, 4, 3, 3,1,2,3) SWIZZLE_READ(wywx, 4, 3, 3,1,3,0) SWIZZLE_READ(wywy, 4, 3, 3,1,3,1)
    SWIZZLE_READ(wywz, 4, 3, 3,1,3,2) SWIZZLE_READ(wyww, 4, 3, 3,1,3,3) SWIZZLE_READ(wzxx, 4, 3, 3,2,0,0) SWIZZLE(wzxy, 4, 3, 3,2,0,1) SWIZZLE_READ(wzxz, 4, 3, 3,2,0,2) SWIZZLE_READ(wzxw, 4, 3, 3,2,0,3)
    SWIZZLE(wzyx, 4, 3, 3,2,1,0) SWIZZLE_READ(wzyy, 4, 3, 3,2,1,1) SWIZZLE_READ(wzyz, 4, 3, 3,2,1,2) SWIZZLE_READ(wzyw, 4, 3, 3,2,1,3) SWIZZLE_READ(wzzx, 4, 3, 3,2,2,0) SWIZZLE_READ(wzzy, 4, 3, 3,2,2,1)
    SWIZZLE_READ(wzzz, 4, 3, 3,2,2,2) SWIZZLE_READ(wzzw, 4, 3, 3,2,2,3) SWIZZLE_READ(wzwx, 4, 3, 3,2,3,0) SWIZZLE_READ(wzwy, 4, 3, 3,2,3,1) SWIZZLE_READ(wzwz, 4, 3, 3,2,3,2) SWIZZLE_READ(wzww, 4, 3, 3,2,3,3)
    SWIZZLE_READ(wwxx, 4, 3, 3,3,0,0) SWIZZLE_READ(wwxy, 4, 3, 3,3,0,1) SWIZZLE_READ(wwxz, 4, 3, 3,3,0,2) SWIZZLE_READ(wwxw, 4, 3, 3,3,0,3) SWIZZLE_READ(wwyx, 4, 3, 3,3,1,0) SWIZZLE_READ(wwyy, 4, 3, 3,3,1,1)
    SWIZZLE_READ(wwyz, 4, 3, 3,3,1,2) SWIZZLE_READ(wwyw, 4, 3, 3,3,1,3) SWIZZLE_READ(wwzx, 4, 3, 3,3,2,0) SWIZZLE_READ(wwzy, 4, 3, 3,3,2,1) SWIZZLE_READ(wwzz, 4, 3, 3,3,2,2) SWIZZLE_READ(wwzw, 4, 3, 3,3,2,3)
    SWIZZLE_READ(wwwx, 4, 3, 3,3,3,0) SWIZZLE_READ(wwwy, 4, 3, 3,3,3,1) SWIZZLE_READ(wwwz, 4, 3, 3,3,3,2) SWIZZLE_READ(wwww, 4, 3, 3,3,3,3)
};

#define VECTOR_TYPES(T) typedef vec<T, 2> T##2; typedef vec<T, 3> T##3; typedef vec<T, 4> T##4;
VECTOR_TYPES(float) VECTOR_TYPES(int) VECTOR_TYPES(uint) VECTOR_TYPES(bool)

#define BINARY(op) \
    template <typename T, int N> vec<T, N> operator op(vec<T, N> a, vec<T, N> b) { return a; } \
    template <typename T, int N> vec<T, N> operator op(vec<T, N> a, T b) { return a; } \
    template <typename T, int N> vec<T, N> operator op(T a, vec<T, N> b) { return b; } \
    template <typename T, int N> vec<T, N> &operator op##=(vec<T, N> &a, vec<T, N> b) { return a; } \
    template <typename T, int N> vec<T, N> &operator op##=(vec<T, N> &a, T b) { return a; }
BINARY(+) BINARY(-) BINARY(*) BINARY(/) BINARY(%) BINARY(&) BINARY(|) BINARY(^) BINARY(<<) BINARY(>>)
#define COMPARE(op) \
    template <typename T, int N> vec<bool, N> operator op(vec<T, N> a, vec<T, N> b) { return vec<bool, N>(false); } \
    template <typename T, int N> vec<bool, N> operator op(vec<T, N> a, T b) { return vec<bool, N>(false); }
COMPARE(<) COMPARE(>) COMPARE(<=) COMPARE(>=) COMPARE(==) COMPARE(!=)
template <typename T, int N> vec<T, N> operator-(vec<T, N> a) { return a; }
template <typename T, int N> vec<T, N> operator~(vec<T, N> a) { return a; }
template <int N> vec<bool, N> operator!(vec<bool, N> a) { return a; }

template <typename T, int C, int R> struct matrix {
    vec<T, R> columns[C];
    matrix() = default;
    explicit matrix(T diagonal) {}
    template <typename... V> matrix(vec<T, R> first, V... rest) { static_assert(sizeof...(V) + 1 == C, "one vector a column"); }
    vec<T, R> &operator[](int i) { return columns[i]; }
    vec<T, R> operator[](int i) const { return columns[i]; }
};
#define MATRIX_TYPES(C, R) typedef matrix<float, C, R> float##C##x##R;
MATRIX_TYPES(2, 2) MATRIX_TYPES(2, 3) MATRIX_TYPES(2, 4) MATRIX_TYPES(3, 2) MATRIX_TYPES(3, 3) MATRIX_TYPES(3, 4) MATRIX_TYPES(4, 2) MATRIX_TYPES(4, 3) MATRIX_TYPES(4, 4)
template <typename T, int C, int R> vec<T, R> operator*(matrix<T, C, R> m, vec<T, C> v) { return m[0]; }
template <typename T, int C, int R> vec<T, C> operator*(vec<T, R> v, matrix<T, C, R> m) { return vec<T, C>(T(0)); }
template <typename T, int C, int R, int K> matrix<T, K, R> operator*(matrix<T, C, R> a, matrix<T, K, C> b) { return matrix<T, K, R>(); }
template <typename T, int C, int R> matrix<T, C, R> operator*(matrix<T, C, R> m, T s) { return m; }
template <typename T, int C, int R> matrix<T, C, R> operator*(T s, matrix<T, C, R> m) { return m; }
template <typename T, int C, int R> matrix<T, C, R> operator+(matrix<T, C, R> a, matrix<T, C, R> b) { return a; }
template <typename T, int C, int R> matrix<T, C, R> operator-(matrix<T, C, R> a, matrix<T, C, R> b) { return a; }

template <typename T, int N> struct array {
    T items[N];
    T &operator[](int i) { return items[i]; }
    const T &operator[](int i) const { return items[i]; }
};

/* the functions: one type throughout, as Metal has them */
#define UNARY(name) template <typename T> T name(T x) { return x; }
UNARY(abs) UNARY(sign) UNARY(floor) UNARY(ceil) UNARY(fract) UNARY(sqrt) UNARY(rsqrt) UNARY(exp) UNARY(exp2) UNARY(log)
UNARY(log2) UNARY(sin) UNARY(cos) UNARY(tan) UNARY(asin) UNARY(acos) UNARY(atan) UNARY(reverse_bits) UNARY(dfdx) UNARY(dfdy) UNARY(fwidth)
template <typename T> T min(T a, T b) { return a; }
template <typename T> T max(T a, T b) { return a; }
template <typename T> T pow(T a, T b) { return a; }
template <typename T> T atan2(T a, T b) { return a; }
template <typename T> T step(T edge, T x) { return x; }
template <typename T> T clamp(T x, T low, T high) { return x; }
template <typename T> T mix(T a, T b, T t) { return a; }
template <typename T> T smoothstep(T low, T high, T x) { return x; }
template <typename T, int N> vec<T, N> select(vec<T, N> a, vec<T, N> b, vec<bool, N> c) { return a; }
template <typename T> T select(T a, T b, bool c) { return a; }
template <typename T, int N> T dot(vec<T, N> a, vec<T, N> b) { return T(0); }
template <typename T, int N> T length(vec<T, N> a) { return T(0); }
template <typename T, int N> T distance(vec<T, N> a, vec<T, N> b) { return T(0); }
template <typename T, int N> vec<T, N> normalize(vec<T, N> a) { return a; }
template <typename T, int N> vec<T, N> reflect(vec<T, N> a, vec<T, N> n) { return a; }
template <typename T, int N> vec<T, N> refract(vec<T, N> a, vec<T, N> n, T eta) { return a; }
template <typename T> vec<T, 3> cross(vec<T, 3> a, vec<T, 3> b) { return a; }
template <int N> bool any(vec<bool, N> v) { return false; }
template <int N> bool all(vec<bool, N> v) { return false; }
template <typename To, typename From> To as_type(From x) { static_assert(sizeof(To) == sizeof(From), "as_type keeps the size"); return To(); }
void discard_fragment();

/* textures */
enum class access { sample, read, write, read_write };
struct sampler {};
struct level { explicit level(float) {} };
struct bias { explicit bias(float) {} };
template <typename T, access A = access::sample> struct texture2d {
    vec<T, 4> sample(sampler, float2) const;
    vec<T, 4> sample(sampler, float2, level) const;
    vec<T, 4> sample(sampler, float2, bias) const;
    vec<T, 4> read(uint2, uint = 0) const;
    void write(vec<T, 4>, uint2) const;
    uint get_width(uint = 0) const;
    uint get_height(uint = 0) const;
    float calculate_clamped_lod(sampler, float2) const;
    float calculate_unclamped_lod(sampler, float2) const;
};
template <typename T> struct texturecube {
    vec<T, 4> sample(sampler, float3) const;
    vec<T, 4> sample(sampler, float3, level) const;
    uint get_width(uint = 0) const;
    uint get_height(uint = 0) const;
};
template <typename T> struct depth2d {
    T sample_compare(sampler, float2, float) const;
    T sample_compare(sampler, float2, float, level) const;
};
template <typename T> struct depthcube_array {
    T sample_compare(sampler, float3, uint, float) const;
    T sample_compare(sampler, float3, uint, float, level) const;
};

/* compute */
struct atomic_uint { uint value; };
enum memory_order { memory_order_relaxed };
uint atomic_fetch_add_explicit(atomic_uint *object, uint value, memory_order order);
enum class mem_flags { mem_none, mem_device, mem_threadgroup };
void threadgroup_barrier(mem_flags flags);

}   // namespace metal
