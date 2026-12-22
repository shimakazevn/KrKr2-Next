#include "ncbind.hpp"

#define NCB_MODULE_NAME TJS_W("shellExecute.dll")

namespace {

tjs_error commandExecuteStub(tTJSVariant *result, tjs_int numparams,
                             tTJSVariant **param, iTJSDispatch2 *objthis) {
    (void)numparams;
    (void)param;
    (void)objthis;
    if(result) {
        iTJSDispatch2 *dict = TJSCreateDictionaryObject();
        tTJSVariant statusVal(TJS_W("error"));
        tTJSVariant exitVal(1);
        dict->PropSet(TJS_MEMBERENSURE, TJS_W("status"), nullptr, &statusVal,
                      dict);
        dict->PropSet(TJS_MEMBERENSURE, TJS_W("exitcode"), nullptr, &exitVal,
                      dict);
        *result = tTJSVariant(dict, dict);
        dict->Release();
    }
    return TJS_S_OK;
}

tjs_error shellExecuteStub(tTJSVariant *result, tjs_int numparams,
                           tTJSVariant **param, iTJSDispatch2 *objthis) {
    (void)numparams;
    (void)param;
    (void)objthis;
    if(result) {
        *result = 0;
    }
    return TJS_S_OK;
}

} // namespace

NCB_ATTACH_FUNCTION(commandExecute, System, commandExecuteStub);
NCB_ATTACH_FUNCTION(terminateProcess, System, shellExecuteStub);
