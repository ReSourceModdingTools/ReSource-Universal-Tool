// Native EFCT operator registration list. To add a family of operators:
// create efct_native_ops_<family>.h exposing EfctNative::Ops<Family>::Register(Registry&),
// include it here and add one call in RegisterAll. A later registration of the same
// (group, name) replaces an earlier one, so keep each operator in exactly one file.
#pragma once
#include <formats/core/render/preview/efct_native_operator.h>
#include <formats/core/render/preview/efct_native_ops_core.h>
#include <formats/core/render/preview/efct_native_ops_init1.h>
#include <formats/core/render/preview/efct_native_ops_init2.h>
#include <formats/core/render/preview/efct_native_ops_init3.h>
#include <formats/core/render/preview/efct_native_ops_update1.h>
#include <formats/core/render/preview/efct_native_ops_update2.h>
#include <formats/core/render/preview/efct_native_ops_update3.h>
#include <formats/core/render/preview/efct_native_ops_update4.h>
#include <formats/core/render/preview/efct_native_ops_emitforce.h>
#include <formats/core/render/preview/efct_native_ops_render.h>
namespace EfctNative
{
inline void RegisterAll(Registry &r)
{
    OpsCore::Register(r);
    OpsInit1::Register(r);
    OpsInit2::Register(r);
    OpsInit3::Register(r);
    OpsUpdate1::Register(r);
    OpsUpdate2::Register(r);
    OpsUpdate3::Register(r);
    OpsUpdate4::Register(r);
    OpsEmitForce::Register(r);
    OpsRender::Register(r);
}
inline const Registry &DefaultRegistry()
{
    static const Registry registry = [] {
        Registry r;
        RegisterAll(r);
        return r;
    }();
    return registry;
}
}
