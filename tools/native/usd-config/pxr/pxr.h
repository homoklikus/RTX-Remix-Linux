#ifndef PXR_H
#define PXR_H
#define PXR_MAJOR_VERSION 0
#define PXR_MINOR_VERSION 25
#define PXR_PATCH_VERSION 11
#define PXR_VERSION 2511
#define PXR_USE_NAMESPACES 1
#define PXR_NS pxr
#define PXR_INTERNAL_NS pxrInternal_v0_25_11__pxrReserved__
#define PXR_NS_GLOBAL ::PXR_NS
namespace PXR_INTERNAL_NS { }
namespace PXR_NS { using namespace PXR_INTERNAL_NS; }
#define PXR_NAMESPACE_OPEN_SCOPE namespace PXR_INTERNAL_NS {
#define PXR_NAMESPACE_CLOSE_SCOPE }
#define PXR_NAMESPACE_USING_DIRECTIVE using namespace PXR_NS;
#define PXR_USE_INTERNAL_BOOST_PYTHON
#endif
