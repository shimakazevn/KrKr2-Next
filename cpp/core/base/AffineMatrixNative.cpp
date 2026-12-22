#include "tjsCommHead.h"

#include "AffineMatrixNative.h"
#include "ScriptMgnIntf.h"
#include "MsgIntf.h"
#include "StorageIntf.h"
#include "tjsArray.h"
#include "tjsDictionary.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <spdlog/spdlog.h>

// The script rounds after every operation, so no fused multiply-add here.
#if defined(__clang__)
#pragma clang fp contract(off)
#endif

namespace {

    enum Method {
        mConstructor, mInitAffine, mInitRotate, mIsIdentity, mCopy, mReset,
        mTranslate, mTranslateInteger, mFlipX, mFlipY, mRotate, mScale, mSlant,
        mMultiply, mTransformBase, mTransformX, mTransformY, mTransform,
        mTransformAreaX, mTransformAreaY, mCalcZoom, mIsNotRotate, mIsOnlyZoom,
        mIsNotZoom, mGetInvert2DDeterminant, mGetInvert2DArea,
        mGetInvert2DAreaY, mFinalize,
        // debug output, and one that fails in the script as well
        mUnsupported
    };

    struct MethodName {
        const tjs_char *Name;
        Method Id;
    };

    // often used ones first
    const MethodName MethodNames[] = {
        { TJS_W("translate"), mTranslate },
        { TJS_W("scale"), mScale },
        { TJS_W("multiply"), mMultiply },
        { TJS_W("transformAreaX"), mTransformAreaX },
        { TJS_W("transformAreaY"), mTransformAreaY },
        { TJS_W("transformX"), mTransformX },
        { TJS_W("transformY"), mTransformY },
        { TJS_W("flipx"), mFlipX },
        { TJS_W("flipy"), mFlipY },
        { TJS_W("rotate"), mRotate },
        { TJS_W("calcZoom"), mCalcZoom },
        { TJS_W("copy"), mCopy },
        { TJS_W("reset"), mReset },
        { TJS_W("isIdentity"), mIsIdentity },
        { TJS_W("isNotRotate"), mIsNotRotate },
        { TJS_W("isOnlyZoom"), mIsOnlyZoom },
        { TJS_W("isNotZoom"), mIsNotZoom },
        { TJS_W("translateInteger"), mTranslateInteger },
        { TJS_W("slant"), mSlant },
        { TJS_W("transform"), mTransform },
        { TJS_W("transformBase"), mTransformBase },
        { TJS_W("getInvert2DDeterminant"), mGetInvert2DDeterminant },
        { TJS_W("getInvert2DArea"), mGetInvert2DArea },
        { TJS_W("getInvert2DAreaY"), mGetInvert2DAreaY },
        { TJS_W("initAffine"), mInitAffine },
        { TJS_W("initRotate"), mInitRotate },
        { TJS_W("AffineMatrix"), mConstructor },
        { TJS_W("finalize"), mFinalize },
        { TJS_W("getInvert2DAreaX"), mUnsupported },
        { TJS_W("show"), mUnsupported },
    };

    bool HasResult(Method id) {
        switch(id) {
            case mIsIdentity:
            case mTransformBase:
            case mTransformX:
            case mTransformY:
            case mTransform:
            case mTransformAreaX:
            case mTransformAreaY:
            case mCalcZoom:
            case mIsNotRotate:
            case mIsOnlyZoom:
            case mIsNotZoom:
            case mGetInvert2DDeterminant:
            case mGetInvert2DArea:
            case mGetInvert2DAreaY:
                return true;
            default:
                return false;
        }
    }

    const MethodName *FindMethod(const tjs_char *name) {
        for(const MethodName &m : MethodNames)
            if(m.Name[0] == name[0] && !TJS_strcmp(m.Name, name))
                return &m;
        return nullptr;
    }

    // "m11".."m44" -> 0..15 by row, or -1
    int ElementIndex(const tjs_char *name) {
        if(name[0] != TJS_W('m') || name[1] < TJS_W('1') ||
           name[1] > TJS_W('4') || name[2] < TJS_W('1') ||
           name[2] > TJS_W('4') || name[3])
            return -1;
        return (name[1] - TJS_W('1')) * 4 + (name[2] - TJS_W('1'));
    }

    const tjs_char *const ElementNames[16] = {
        TJS_W("m11"), TJS_W("m12"), TJS_W("m13"), TJS_W("m14"),
        TJS_W("m21"), TJS_W("m22"), TJS_W("m23"), TJS_W("m24"),
        TJS_W("m31"), TJS_W("m32"), TJS_W("m33"), TJS_W("m34"),
        TJS_W("m41"), TJS_W("m42"), TJS_W("m43"), TJS_W("m44")
    };

    double GetMember(iTJSDispatch2 *obj, const tjs_char *name) {
        tTJSVariant v;
        if(!obj || TJS_FAILED(obj->PropGet(0, name, nullptr, &v, obj)))
            return 0;
        return v.AsReal();
    }

    void SetArray(tTJSVariant *result, const double *values, int count) {
        if(!result)
            return;
        iTJSDispatch2 *array = TJSCreateArrayObject();
        for(int i = 0; i < count; i++) {
            tTJSVariant v(values[i]);
            array->PropSetByNum(TJS_MEMBERENSURE, i, &v, array);
        }
        *result = tTJSVariant(array, array);
        array->Release();
    }

    // What reading a method gives, for "typeof m.scale" or a stored method.
    class BoundMethod : public tTJSDispatch {
        iTJSDispatch2 *Owner;
        const tjs_char *Name;

    public:
        BoundMethod(iTJSDispatch2 *owner, const tjs_char *name) :
            Owner(owner), Name(name) {
            Owner->AddRef();
        }

        ~BoundMethod() override { Owner->Release(); }

        tjs_error FuncCall(tjs_uint32 flag, const tjs_char *name,
                           tjs_uint32 *hint, tTJSVariant *result, tjs_int n,
                           tTJSVariant **p, iTJSDispatch2 *) override {
            if(name)
                return TJS_E_MEMBERNOTFOUND;
            return Owner->FuncCall(flag, Name, nullptr, result, n, p, Owner);
        }

        tjs_error IsValid(tjs_uint32 flag, const tjs_char *name,
                          tjs_uint32 *hint, iTJSDispatch2 *) override {
            return name ? TJS_E_MEMBERNOTFOUND : TJS_S_TRUE;
        }

        tjs_error IsInstanceOf(tjs_uint32 flag, const tjs_char *name,
                               tjs_uint32 *hint, const tjs_char *classname,
                               iTJSDispatch2 *) override {
            if(name)
                return TJS_E_MEMBERNOTFOUND;
            return !TJS_strcmp(classname, TJS_W("Function")) ? TJS_S_TRUE
                                                            : TJS_S_FALSE;
        }
    };

    class MatrixObject : public tTJSDispatch {
        double m[16];

        double Base(double x, double y, double z) const {
            return m[12] * x + m[13] * y + m[14] * z + m[15];
        }

        bool IsNotRotate() const {
            return !m[1] && !m[4] && !m[12] && !m[13];
        }

        bool IsOnlyZoom() const {
            return IsNotRotate() && m[0] > 0 && m[5] > 0;
        }

        void Reset() {
            for(int i = 0; i < 16; i++)
                m[i] = i % 5 ? 0 : 1;
        }

        void Copy(iTJSDispatch2 *src) {
            if(auto *other = dynamic_cast<MatrixObject *>(src)) {
                memmove(m, other->m, sizeof(m));
                return;
            }
            for(int i = 0; i < 16; i++)
                m[i] = GetMember(src, ElementNames[i]);
        }

        void Multiply(iTJSDispatch2 *src) {
            double b[16], r[16];
            if(auto *other = dynamic_cast<MatrixObject *>(src))
                memcpy(b, other->m, sizeof(b));
            else
                for(int i = 0; i < 16; i++)
                    b[i] = GetMember(src, ElementNames[i]);
            for(int y = 0; y < 4; y++)
                for(int x = 0; x < 4; x++)
                    r[y * 4 + x] = m[y * 4] * b[x] + m[y * 4 + 1] * b[4 + x] +
                        m[y * 4 + 2] * b[8 + x] + m[y * 4 + 3] * b[12 + x];
            memcpy(m, r, sizeof(m));
        }

        void InitRotate(double x, double y, double z) {
            x = x * M_PI * 2 / 360;
            y = y * M_PI * 2 / 360;
            z = z * M_PI * 2 / 360;
            const double cx = std::cos(x), sx = std::sin(x), cy = std::cos(y),
                         sy = std::sin(y), cz = std::cos(z), sz = std::sin(z);
            const double sxsy = sx * sy, cxsy = cx * sy;
            const double r[16] = { cy * cz,
                                   cy * sz,
                                   -sy,
                                   0,
                                   sxsy * cz - cx * sz,
                                   sxsy * sz + cx * cz,
                                   sx * cy,
                                   0,
                                   cxsy * cz + sx * sz,
                                   cxsy * sz - sx * cz,
                                   cx * cy,
                                   0,
                                   0,
                                   0,
                                   0,
                                   1 };
            memcpy(m, r, sizeof(m));
        }

        void Rotate(double angle) {
            const double rad = angle * M_PI * 2 / 360;
            const double s = std::sin(rad), c = std::cos(rad);
            for(int i = 0; i < 12; i += 4) {
                const double a = m[i], b = m[i + 1];
                m[i] = a * c + b * s;
                m[i + 1] = b * c - a * s;
            }
        }

        double CalcZoom() const {
            const double x = m[3] / m[15], y = m[7] / m[15];
            const double xx = (m[0] + m[3]) / (m[12] + m[15]) - x;
            const double yx = (m[1] + m[3]) / (m[13] + m[15]) - x;
            const double xy = (m[4] + m[7]) / (m[12] + m[15]) - y;
            const double yy = (m[5] + m[7]) / (m[13] + m[15]) - y;
            const double zoom = std::max(std::sqrt(xx * xx + yx * yx),
                                         std::sqrt(xy * xy + yy * yy));
            return (double)(tjs_int64)(zoom * 100) / 100.0;
        }

        // row 0 for x, 1 for y: the corners of a w * h rectangle
        void TransformArea(int row, double w, double h,
                           tTJSVariant *result) const {
            const double *r = m + row * 4, *b = m + 12;
            const double v[4] = {
                r[3] / b[3], (r[0] * w + r[3]) / (b[0] * w + b[3]),
                (r[1] * h + r[3]) / (b[1] * h + b[3]),
                (r[0] * w + r[1] * h + r[3]) / (b[0] * w + b[1] * h + b[3])
            };
            SetArray(result, v, 4);
        }

        // [x0, y0, x1, y1] of the inverse; false without one
        bool InvertArea(double w, double h, double det, double *v) const {
            if(det == 0)
                return false;
            const double a = m[5] * m[15] / det, b = -m[3] * m[5] / det;
            const double c = m[0] * m[15] / det, d = -m[0] * m[7] / det;
            const double e = m[0] * m[5] / det;
            v[0] = b / e;
            v[1] = d / e;
            v[2] = (a * w + b) / e;
            v[3] = (c * h + d) / e;
            return true;
        }

        void Call(Method id, tTJSVariant *result, tjs_int n, tTJSVariant **p) {
            // a missing argument and void count as 0, like in the script
            auto num = [&](int i) {
                return i < n && p[i]->Type() != tvtVoid ? (double)p[i]->AsReal()
                                                        : 0.0;
            };
            auto ret = [&](const tTJSVariant &v) {
                if(result)
                    *result = v;
            };
            const double x = num(0), y = num(1), z = num(2);
            double v[4];
            switch(id) {
                case mInitAffine: {
                    const double r[16] = { x, y,      0, num(4), z, num(3),
                                           0, num(5), 0, 0,      1, 0,
                                           0, 0,      0, 1 };
                    memcpy(m, r, sizeof(m));
                    break;
                }
                case mInitRotate:
                    InitRotate(x, y, z);
                    break;
                case mIsIdentity: {
                    bool identity = true;
                    for(int i = 0; i < 16; i++)
                        identity = identity && m[i] == (i % 5 ? 0 : 1);
                    ret((tjs_int)identity);
                    break;
                }
                case mReset:
                    Reset();
                    break;
                case mTranslate:
                    for(int i = 0; i < 16; i += 4)
                        m[i + 3] += m[i] * x + m[i + 1] * y + m[i + 2] * z;
                    break;
                case mTranslateInteger:
                    for(int i = 0; i < 16; i += 4)
                        m[i + 3] += (double)(tjs_int64)(
                            m[i] * x + m[i + 1] * y + m[i + 2] * z);
                    break;
                case mFlipX:
                    for(int i = 0; i < 16; i += 4)
                        m[i] = -m[i];
                    break;
                case mFlipY:
                    for(int i = 1; i < 16; i += 4)
                        m[i] = -m[i];
                    break;
                case mRotate:
                    Rotate(x);
                    break;
                case mScale: {
                    const double sz =
                        n > 2 && p[2]->Type() != tvtVoid ? z : 1.0;
                    for(int i = 0; i < 12; i += 4) {
                        m[i] *= x;
                        m[i + 1] *= y;
                        m[i + 2] *= sz;
                    }
                    break;
                }
                case mSlant:
                    for(int i = 0; i < 12; i += 4) {
                        const double a = m[i], b = m[i + 1];
                        m[i] = a + b * y;
                        m[i + 1] = a * x + b;
                    }
                    break;
                case mTransformBase:
                    ret(Base(x, y, z));
                    break;
                case mTransformX:
                    ret((m[0] * x + m[1] * y + m[2] * z + m[3]) /
                        Base(x, y, z));
                    break;
                case mTransformY:
                    ret((m[4] * x + m[5] * y + m[6] * z + m[7]) /
                        Base(x, y, z));
                    break;
                case mTransformAreaX:
                    TransformArea(0, x, y, result);
                    break;
                case mTransformAreaY:
                    TransformArea(1, x, y, result);
                    break;
                case mCalcZoom:
                    ret(CalcZoom());
                    break;
                case mIsNotRotate:
                    ret((tjs_int)IsNotRotate());
                    break;
                case mIsOnlyZoom:
                    ret((tjs_int)IsOnlyZoom());
                    break;
                case mIsNotZoom:
                    ret((tjs_int)(IsNotRotate() && m[0] == 1 && m[5] == 1));
                    break;
                case mGetInvert2DDeterminant:
                    ret(Determinant(n > 0 && p[0]->operator bool()));
                    break;
                case mGetInvert2DArea:
                    if(InvertArea(
                           x, y, Determinant(n > 2 && p[2]->operator bool()),
                           v)) {
                        // the script returns the size, not the corner
                        v[2] -= v[0];
                        v[3] -= v[1];
                        SetArray(result, v, 4);
                    } else {
                        ret(tTJSVariant());
                    }
                    break;
                case mGetInvert2DAreaY:
                    if(InvertArea(
                           0, x, Determinant(n > 1 && p[1]->operator bool()),
                           v)) {
                        const double r[2] = { v[1], v[3] };
                        SetArray(result, r, 2);
                    } else {
                        ret(tTJSVariant());
                    }
                    break;
                default:
                    break;
            }
        }

        double Determinant(bool force) const {
            return force || IsOnlyZoom() ? m[0] * m[5] * m[15] : 0;
        }

    public:
        MatrixObject() { Reset(); }

        void Construct(tjs_int n, tTJSVariant **p) {
            if(n > 0 && p[0]->Type() != tvtVoid)
                Copy(p[0]->AsObjectNoAddRef());
            else
                Reset();
        }

        tjs_error FuncCall(tjs_uint32 flag, const tjs_char *name,
                           tjs_uint32 *hint, tTJSVariant *result, tjs_int n,
                           tTJSVariant **p, iTJSDispatch2 *objthis) override {
            if(!name)
                return TJS_E_INVALIDTYPE;
            const MethodName *method = FindMethod(name);
            if(!method || method->Id == mUnsupported)
                return TJS_E_MEMBERNOTFOUND;
            // |result| may be the same variable as an argument, so the methods
            // write it last
            const bool procedure = !HasResult(method->Id);
            switch(method->Id) {
                case mConstructor:
                    Construct(n, p);
                    break;
                case mCopy:
                case mMultiply:
                case mTransform: {
                    if(n < 1)
                        return TJS_E_BADPARAMCOUNT;
                    iTJSDispatch2 *arg = p[0]->AsObjectNoAddRef();
                    if(method->Id == mCopy) {
                        Copy(arg);
                    } else if(method->Id == mMultiply) {
                        Multiply(arg);
                    } else {
                        const double x = GetMember(arg, TJS_W("x"));
                        const double y = GetMember(arg, TJS_W("y"));
                        const double z = GetMember(arg, TJS_W("z"));
                        const double base = Base(x, y, z);
                        double v[3];
                        for(int i = 0; i < 3; i++)
                            v[i] = (m[i * 4] * x + m[i * 4 + 1] * y +
                                    m[i * 4 + 2] * z + m[i * 4 + 3]) /
                                base;
                        SetArray(result, v, 3);
                    }
                    break;
                }
                default:
                    Call(method->Id, result, n, p);
                    break;
            }
            if(procedure && result)
                result->Clear();
            return TJS_S_OK;
        }

        tjs_error PropGet(tjs_uint32 flag, const tjs_char *name,
                          tjs_uint32 *hint, tTJSVariant *result,
                          iTJSDispatch2 *objthis) override {
            if(!name)
                return TJS_E_NOTIMPL;
            const int i = ElementIndex(name);
            if(i < 0) {
                const MethodName *method = FindMethod(name);
                if(!method || method->Id == mUnsupported)
                    return TJS_E_MEMBERNOTFOUND;
                if(result) {
                    auto *bound = new BoundMethod(this, method->Name);
                    *result = tTJSVariant(bound, this);
                    bound->Release();
                }
                return TJS_S_OK;
            }
            if(result)
                *result = m[i];
            return TJS_S_OK;
        }

        tjs_error PropSet(tjs_uint32 flag, const tjs_char *name,
                          tjs_uint32 *hint, const tTJSVariant *param,
                          iTJSDispatch2 *objthis) override {
            if(!name)
                return TJS_E_NOTIMPL;
            const int i = ElementIndex(name);
            if(i < 0)
                return TJS_E_MEMBERNOTFOUND;
            m[i] = param->AsReal();
            return TJS_S_OK;
        }

        tjs_error Invalidate(tjs_uint32 flag, const tjs_char *name,
                             tjs_uint32 *hint, iTJSDispatch2 *) override {
            return name ? TJS_E_MEMBERNOTFOUND : TJS_S_TRUE;
        }

        tjs_error IsValid(tjs_uint32 flag, const tjs_char *name,
                          tjs_uint32 *hint, iTJSDispatch2 *) override {
            return name ? TJS_E_MEMBERNOTFOUND : TJS_S_TRUE;
        }

        tjs_error IsInstanceOf(tjs_uint32 flag, const tjs_char *name,
                               tjs_uint32 *hint, const tjs_char *classname,
                               iTJSDispatch2 *) override {
            if(name)
                return TJS_E_MEMBERNOTFOUND;
            return !TJS_strcmp(classname, TJS_W("AffineMatrix")) ||
                    !TJS_strcmp(classname, TJS_W("Object"))
                ? TJS_S_TRUE
                : TJS_S_FALSE;
        }
    };

    class MatrixClass : public tTJSDispatch {
    public:
        tjs_error CreateNew(tjs_uint32 flag, const tjs_char *name,
                            tjs_uint32 *hint, iTJSDispatch2 **result, tjs_int n,
                            tTJSVariant **p, iTJSDispatch2 *) override {
            if(name)
                return TJS_E_MEMBERNOTFOUND;
            auto *obj = new MatrixObject();
            try {
                obj->Construct(n, p);
            } catch(...) {
                obj->Release();
                throw;
            }
            *result = obj;
            return TJS_S_OK;
        }

        tjs_error IsValid(tjs_uint32 flag, const tjs_char *name,
                          tjs_uint32 *hint, iTJSDispatch2 *) override {
            return name ? TJS_E_MEMBERNOTFOUND : TJS_S_TRUE;
        }

        tjs_error IsInstanceOf(tjs_uint32 flag, const tjs_char *name,
                               tjs_uint32 *hint, const tjs_char *classname,
                               iTJSDispatch2 *) override {
            if(name)
                return TJS_E_MEMBERNOTFOUND;
            return !TJS_strcmp(classname, TJS_W("Class")) ? TJS_S_TRUE
                                                         : TJS_S_FALSE;
        }
    };

    // finds members of a script object that MatrixObject does not have
    class MemberCheck : public tTJSDispatch {
    public:
        ttstr Unknown;

        tjs_error FuncCall(tjs_uint32 flag, const tjs_char *name,
                           tjs_uint32 *hint, tTJSVariant *result, tjs_int n,
                           tTJSVariant **p, iTJSDispatch2 *) override {
            const ttstr member(*p[0]);
            if(ElementIndex(member.c_str()) < 0 && !FindMethod(member.c_str()))
                Unknown = member;
            if(result)
                *result = (tjs_int)1;
            return TJS_S_OK;
        }
    };

    struct Ref { // owns one reference
        iTJSDispatch2 *Obj = nullptr;
        ~Ref() {
            if(Obj)
                Obj->Release();
        }
    };

    tTJSVariant CallMethod(iTJSDispatch2 *obj, const tjs_char *name,
                           std::initializer_list<tTJSVariant> args) {
        std::vector<tTJSVariant> values(args);
        std::vector<tTJSVariant *> params;
        for(tTJSVariant &v : values)
            params.push_back(&v);
        tTJSVariant result;
        if(TJS_FAILED(obj->FuncCall(0, name, nullptr, &result,
                                    (tjs_int)params.size(), params.data(),
                                    obj)))
            TVPThrowExceptionMessage(name);
        return result;
    }

    bool Near(double a, double b) {
        return a == b || std::fabs(a - b) <= 1e-9 * (1 + std::fabs(a));
    }

    bool SameArray(const tTJSVariant &a, const tTJSVariant &b, int count) {
        if(a.Type() != tvtObject || b.Type() != tvtObject)
            return a.Type() == b.Type();
        for(int i = 0; i < count; i++) {
            tTJSVariant x, y;
            iTJSDispatch2 *ao = a.AsObjectNoAddRef(), *bo = b.AsObjectNoAddRef();
            ao->PropGetByNum(0, i, &x, ao);
            bo->PropGetByNum(0, i, &y, bo);
            if(x.Type() == tvtVoid || !Near(x.AsReal(), y.AsReal()))
                return false;
        }
        return true;
    }

    // Runs the same calls on both classes. Returns the name of the first that
    // differs, or an empty string.
    ttstr Compare(iTJSDispatch2 *script, iTJSDispatch2 *native) {
        Ref a, b, a2, b2;
        if(TJS_FAILED(script->CreateNew(0, nullptr, nullptr, &a.Obj, 0, nullptr,
                                        script)) ||
           TJS_FAILED(script->CreateNew(0, nullptr, nullptr, &a2.Obj, 0,
                                        nullptr, script)))
            return TJS_W("new");
        native->CreateNew(0, nullptr, nullptr, &b.Obj, 0, nullptr, native);
        native->CreateNew(0, nullptr, nullptr, &b2.Obj, 0, nullptr, native);

        MemberCheck check;
        tTJSVariantClosure callback(&check, nullptr);
        a.Obj->EnumMembers(TJS_IGNOREPROP, &callback, a.Obj);
        if(!check.Unknown.IsEmpty())
            return check.Unknown;

        // scripts ask "typeof m.transformAreaX" before they call it
        for(const MethodName &method : MethodNames) {
            if(method.Id == mUnsupported || method.Id == mFinalize ||
               method.Id == mConstructor)
                continue;
            tTJSVariant x, y;
            a.Obj->PropGet(0, method.Name, nullptr, &x, a.Obj);
            b.Obj->PropGet(0, method.Name, nullptr, &y, b.Obj);
            if(x.Type() != y.Type())
                return method.Name;
        }
        {
            tTJSVariant x(3.0), y(4.0);
            tTJSVariant *params[] = { &x, &y };
            b.Obj->FuncCall(0, TJS_W("transformX"), nullptr, &x, 2, params,
                            b.Obj);
            if(x.Type() != tvtReal || x.AsReal() != 3.0)
                return TJS_W("result");
        }

        auto same = [&] {
            for(const tjs_char *name : ElementNames)
                if(!Near(GetMember(a.Obj, name), GetMember(b.Obj, name)))
                    return false;
            return true;
        };
        struct Step {
            const tjs_char *Name;
            std::initializer_list<tTJSVariant> Args;
        };
        auto run = [&](std::initializer_list<Step> steps) {
            for(const Step &s : steps) {
                const tTJSVariant ra = CallMethod(a.Obj, s.Name, s.Args);
                const tTJSVariant rb = CallMethod(b.Obj, s.Name, s.Args);
                const bool ok = ra.Type() == tvtObject
                    ? SameArray(ra, rb, 2)
                    : ra.Type() == tvtVoid ? rb.Type() == tvtVoid
                                           : Near(ra.AsReal(), rb.AsReal());
                if(!ok || !same())
                    return ttstr(s.Name);
            }
            return ttstr();
        };

        ttstr bad = run({ { TJS_W("isIdentity"), {} },
                          { TJS_W("isNotZoom"), {} },
                          { TJS_W("scale"), { 1.25, 0.75 } },
                          { TJS_W("translate"), { 31, -17.5 } },
                          { TJS_W("isOnlyZoom"), {} },
                          { TJS_W("getInvert2DDeterminant"), {} },
                          { TJS_W("getInvert2DArea"), { 640, 360 } },
                          { TJS_W("getInvert2DAreaY"), { 360 } },
                          { TJS_W("calcZoom"), {} },
                          { TJS_W("rotate"), { 33.3 } },
                          { TJS_W("isNotRotate"), {} },
                          { TJS_W("slant"), { 0.2, -0.1 } },
                          { TJS_W("flipx"), {} },
                          { TJS_W("translateInteger"), { 5.7, 3.2, 1 } },
                          { TJS_W("flipy"), {} },
                          { TJS_W("getInvert2DArea"), { 640, 360 } },
                          { TJS_W("getInvert2DArea"), { 640, 360, 1 } },
                          { TJS_W("isIdentity"), {} } });
        if(!bad.IsEmpty())
            return bad;

        // the way the camera does it
        const tTJSVariant one((tjs_int)1), zero((tjs_int)0);
        for(iTJSDispatch2 *o : { a2.Obj, b2.Obj }) {
            CallMethod(o, TJS_W("initRotate"), { 10, 20, 30 });
            o->PropSet(0, TJS_W("m43"), nullptr, &one, o);
            o->PropSet(0, TJS_W("m44"), nullptr, &zero, o);
        }
        CallMethod(a.Obj, TJS_W("multiply"), { tTJSVariant(a2.Obj, a2.Obj) });
        CallMethod(b.Obj, TJS_W("multiply"), { tTJSVariant(b2.Obj, b2.Obj) });
        if(!same())
            return TJS_W("multiply");
        bad = run({ { TJS_W("translate"), { 3, 4, 1.5 } },
                    { TJS_W("transformX"), { 100, 50 } },
                    { TJS_W("transformY"), { 100, 50, 2 } },
                    { TJS_W("transformBase"), { 7 } },
                    { TJS_W("calcZoom"), {} } });
        if(!bad.IsEmpty())
            return bad;
        for(const tjs_char *name :
            { TJS_W("transformAreaX"), TJS_W("transformAreaY") })
            if(!SameArray(CallMethod(a.Obj, name, { 640, 360 }),
                          CallMethod(b.Obj, name, { 640, 360 }), 4))
                return name;
        Ref point;
        point.Obj = TJSCreateDictionaryObject();
        const tTJSVariant px(12.5), py(-8);
        point.Obj->PropSet(TJS_MEMBERENSURE, TJS_W("x"), nullptr, &px,
                           point.Obj);
        point.Obj->PropSet(TJS_MEMBERENSURE, TJS_W("y"), nullptr, &py,
                           point.Obj);
        const tTJSVariant pv(point.Obj, point.Obj);
        if(!SameArray(CallMethod(a.Obj, TJS_W("transform"), { pv }),
                      CallMethod(b.Obj, TJS_W("transform"), { pv }), 3))
            return TJS_W("transform");
        CallMethod(a2.Obj, TJS_W("copy"), { tTJSVariant(a.Obj, a.Obj) });
        CallMethod(b2.Obj, TJS_W("copy"), { tTJSVariant(a.Obj, a.Obj) });
        for(const tjs_char *name : ElementNames)
            if(!Near(GetMember(a2.Obj, name), GetMember(b2.Obj, name)))
                return TJS_W("copy");
        return run({ { TJS_W("initAffine"), { 1, 2, 3, 4, 5, 6 } },
                     { TJS_W("isIdentity"), {} },
                     { TJS_W("reset"), {} },
                     { TJS_W("isIdentity"), {} } });
    }

} // namespace

void TVPReplaceAffineMatrixClass(const ttstr &storage, iTJSDispatch2 *context) {
    ttstr name(TVPExtractStorageName(storage));
    name.ToLowerCase();
    if(name != TJS_W("affinematrix.tjs"))
        return;

    Ref global, native;
    if(!context)
        context = global.Obj = TVPGetScriptDispatch();
    tTJSVariant value;
    if(!context ||
       TJS_FAILED(context->PropGet(TJS_IGNOREPROP, TJS_W("AffineMatrix"),
                                   nullptr, &value, context)) ||
       value.Type() != tvtObject || !value.AsObjectNoAddRef())
        return;

    native.Obj = new MatrixClass();
    try {
        const ttstr difference = Compare(value.AsObjectNoAddRef(), native.Obj);
        if(!difference.IsEmpty()) {
            spdlog::warn("AffineMatrix: keeping the script class, differs: {}",
                         difference.AsStdString());
            return;
        }
    } catch(eTJS &e) {
        spdlog::warn("AffineMatrix: keeping the script class: {}",
                     e.GetMessage().AsStdString());
        return;
    }
    value = tTJSVariant(native.Obj, nullptr);
    context->PropSet(TJS_MEMBERENSURE | TJS_IGNOREPROP, TJS_W("AffineMatrix"),
                     nullptr, &value, context);
    spdlog::info("AffineMatrix: using the native class");
}
