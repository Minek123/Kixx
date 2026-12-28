#ifndef KIXX_WIC_COMPAT_H
#define KIXX_WIC_COMPAT_H

// The WIC interfaces use stdcall methods with the object as their first
// argument. Reserved fields preserve the published COM method offsets.
typedef struct IWICImagingFactory IWICImagingFactory;
typedef struct IWICBitmapDecoder IWICBitmapDecoder;
typedef struct IWICBitmapFrameDecode IWICBitmapFrameDecode;
typedef struct IWICBitmapScaler IWICBitmapScaler;
typedef struct IWICFormatConverter IWICFormatConverter;
typedef struct IWICBitmapSource IWICBitmapSource;
typedef struct IWICBitmapClipper IWICBitmapClipper;

typedef struct { INT X, Y, Width, Height; } WICRect;

#define WIC_UNKNOWN_METHODS(Type) \
    void *queryInterface, *addRef; \
    ULONG (WINAPI *Release)(Type *)

#define WIC_SOURCE_METHODS(Type) \
    WIC_UNKNOWN_METHODS(Type); \
    HRESULT (WINAPI *GetSize)(Type *, UINT *, UINT *); \
    void *getPixelFormat, *getResolution, *copyPalette; \
    HRESULT (WINAPI *CopyPixels)(Type *, const void *, UINT, UINT, BYTE *)

struct WicFactoryMethods {
    WIC_UNKNOWN_METHODS(IWICImagingFactory);
    HRESULT (WINAPI *CreateDecoderFromFilename)(IWICImagingFactory *, const WCHAR *,
                                               const GUID *, DWORD, int, IWICBitmapDecoder **);
    void *reserved[6];
    HRESULT (WINAPI *CreateFormatConverter)(IWICImagingFactory *, IWICFormatConverter **);
    HRESULT (WINAPI *CreateBitmapScaler)(IWICImagingFactory *, IWICBitmapScaler **);
    HRESULT (WINAPI *CreateBitmapClipper)(IWICImagingFactory *, IWICBitmapClipper **);
};
struct WicDecoderMethods {
    WIC_UNKNOWN_METHODS(IWICBitmapDecoder);
    void *reserved[10];
    HRESULT (WINAPI *GetFrame)(IWICBitmapDecoder *, UINT, IWICBitmapFrameDecode **);
};
struct WicFrameMethods {
    WIC_SOURCE_METHODS(IWICBitmapFrameDecode);
};
struct WicScalerMethods {
    WIC_SOURCE_METHODS(IWICBitmapScaler);
    HRESULT (WINAPI *Initialize)(IWICBitmapScaler *, IWICBitmapSource *, UINT, UINT, int);
};
struct WicClipperMethods {
    WIC_SOURCE_METHODS(IWICBitmapClipper);
    HRESULT (WINAPI *Initialize)(IWICBitmapClipper *, IWICBitmapSource *, const WICRect *);
};
struct WicConverterMethods {
    WIC_SOURCE_METHODS(IWICFormatConverter);
    HRESULT (WINAPI *Initialize)(IWICFormatConverter *, IWICBitmapSource *, const GUID *,
                                 int, void *, double, int);
};

struct IWICImagingFactory { const struct WicFactoryMethods *methods; };
struct IWICBitmapDecoder { const struct WicDecoderMethods *methods; };
struct IWICBitmapFrameDecode { const struct WicFrameMethods *methods; };
struct IWICBitmapClipper { const struct WicClipperMethods *methods; };
struct IWICBitmapScaler { const struct WicScalerMethods *methods; };
struct IWICFormatConverter { const struct WicConverterMethods *methods; };

#define IWICImagingFactory_CreateDecoderFromFilename(p,a,b,c,d,e) ((p)->methods->CreateDecoderFromFilename(p,a,b,c,d,e))
#define IWICImagingFactory_CreateBitmapScaler(p,a) ((p)->methods->CreateBitmapScaler(p,a))
#define IWICImagingFactory_CreateFormatConverter(p,a) ((p)->methods->CreateFormatConverter(p,a))
#define IWICBitmapDecoder_GetFrame(p,a,b) ((p)->methods->GetFrame(p,a,b))
#define IWICBitmapFrameDecode_GetSize(p,a,b) ((p)->methods->GetSize(p,a,b))
#define IWICImagingFactory_CreateBitmapClipper(p,a) ((p)->methods->CreateBitmapClipper(p,a))
#define IWICBitmapClipper_Initialize(p,a,b) ((p)->methods->Initialize(p,a,b))
#define IWICBitmapClipper_Release WIC_RELEASE
#define IWICBitmapScaler_Initialize(p,a,b,c,d) ((p)->methods->Initialize(p,a,b,c,d))
#define IWICFormatConverter_Initialize(p,a,b,c,d,e,f) ((p)->methods->Initialize(p,a,b,c,d,e,f))
#define IWICFormatConverter_CopyPixels(p,a,b,c,d) ((p)->methods->CopyPixels(p,a,b,c,d))
#define WIC_RELEASE(p) ((p)->methods->Release(p))
#define IWICImagingFactory_Release WIC_RELEASE
#define IWICBitmapDecoder_Release WIC_RELEASE
#define IWICBitmapFrameDecode_Release WIC_RELEASE
#define IWICBitmapScaler_Release WIC_RELEASE
#define IWICFormatConverter_Release WIC_RELEASE

enum {
    WICDecodeMetadataCacheOnDemand = 0,
    WICBitmapInterpolationModeFant = 3,
    WICBitmapDitherTypeNone = 0,
    WICBitmapPaletteTypeCustom = 0
};

static const GUID CLSID_WICImagingFactory =
    {0xcacaf262,0x9370,0x4615,{0xa1,0x3b,0x9f,0x55,0x39,0xda,0x4c,0x0a}};
static const GUID IID_IWICImagingFactory =
    {0xec5ec8a9,0xc395,0x4314,{0x9c,0x77,0x54,0xd7,0xa9,0x35,0xff,0x70}};
static const GUID GUID_WICPixelFormat32bppBGR =
    {0x6fddc324,0x4e03,0x4bfe,{0xb1,0x85,0x3d,0x77,0x76,0x8d,0xc9,0x0e}};

#endif
