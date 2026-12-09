#include "guest_vm.h"
#include "lang.h"
#include "wasm_export.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "files_store.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static wasm_module_t module;
static wasm_module_inst_t instance;
static wasm_exec_env_t env;
static wasm_function_inst_t start, event, stop;
static void *pool;
static bool live;
static int64_t last_call_us;
static guest_view_t view;

/* Reject implicit entry points and native imports before WAMR instantiates.
   WAMR performs the full type, section, instruction and address validation. */
typedef struct { const uint8_t *p, *end; } reader_t;
static bool u32(reader_t *r, uint32_t *value)
{
    *value = 0;
    for (int i=0; i<5 && r->p < r->end; i++) {
        uint8_t b = *r->p++;
        if (i==4 && b>15) return false;
        *value |= (uint32_t)(b & 127) << (7*i);
        if (!(b & 128)) return true;
    }
    return false;
}
static bool name(reader_t *r, char out[32])
{
    uint32_t n;
    if (!u32(r,&n) || n>=32 || n>(size_t)(r->end-r->p) || memchr(r->p,0,n)) return false;
    memcpy(out,r->p,n); out[n]=0; r->p+=n;
    return true;
}
static bool guest_profile(const uint8_t *data, size_t len, unsigned limit)
{
    if (!data || len<8 || len>1024*1024 || memcmp(data,"\0asm\1\0\0\0",8) || !limit || limit>8) return false;
    reader_t src={data+8,data+len};
    bool memory=false,exports=false;
    while (src.p<src.end) {
        uint8_t tag=*src.p++;
        uint32_t size, count, a, b;
        if (!u32(&src,&size) || size>(size_t)(src.end-src.p)) return false;
        reader_t r={src.p,src.p+size};
        src.p+=size;
        if (tag==8 || tag>12) return false;
        if (tag==2) {
            if (!u32(&r,&count) || count>2) return false;
            unsigned seen=0;
            for (unsigned i=0;i<count;i++) {
                char ns[32],symbol[32];
                if (!name(&r,ns) || strcmp(ns,"daylight_v1") || !name(&r,symbol) ||
                    (strcmp(symbol,"ui_number") && strcmp(symbol,"ui_button")) ||
                    r.p==r.end || *r.p++!=0 || !u32(&r,&a)) return false;
                unsigned bit=!strcmp(symbol,"ui_number")?1:2;
                if(seen&bit)return false;
                seen|=bit;
            }
        } else if (tag==5) {
            if (memory || !u32(&r,&count) || count!=1 || r.p==r.end || *r.p++!=1 ||
                !u32(&r,&a) || !u32(&r,&b) || a<1 || a>b || b>limit) return false;
            memory=true;
        } else if (tag==7) {
            if (!u32(&r,&count) || count!=4) return false;
            unsigned mask=0;
            for (unsigned i=0;i<count;i++) {
                char symbol[32];
                if (!name(&r,symbol) || r.p==r.end) return false;
                unsigned kind=*r.p++, bit=0;
                if (!strcmp(symbol,"memory") && kind==2) bit=1;
                if (!strcmp(symbol,"dl_start") && !kind) bit=2;
                if (!strcmp(symbol,"dl_event") && !kind) bit=4;
                if (!strcmp(symbol,"dl_stop") && !kind) bit=8;
                if (!bit || !u32(&r,&a)) return false;
                mask |= bit;
            }
            if(mask!=15 || exports) return false;
            exports=true;
        } else continue;
        if(r.p!=r.end) return false;
    }
    return memory && exports;
}

static void number(wasm_exec_env_t ctx, int32_t n) { (void)ctx; view.number=n; }
static void button(wasm_exec_env_t ctx, int32_t id, uint32_t ptr, uint32_t n)
{
    wasm_module_inst_t inst=wasm_runtime_get_module_inst(ctx);
    if (!n || n>48 || !wasm_runtime_validate_app_addr(inst,ptr,n)) {
        wasm_runtime_set_exception(inst,"Invalid button label"); return;
    }
    const char *p=wasm_runtime_addr_app_to_native(inst,ptr);
    if(!p || !files_utf8(p,n,false)){wasm_runtime_set_exception(inst,"Invalid label encoding");return;}
    for(unsigned i=0;i<n;i++) if((uint8_t)p[i]<32 || p[i]==127) {
        wasm_runtime_set_exception(inst,"Invalid label text"); return;
    }
    memcpy(view.button,p,n); view.button[n]=0; view.action=id;
}
static NativeSymbol imports[]={
    {"ui_number",number,"(i)",NULL}, {"ui_button",button,"(iii)",NULL}
};
static bool linked_imports(void)
{
    int32_t total=wasm_runtime_get_import_count(module);
    if(total<0 || total>2)return false;
    for(int32_t i=0;i<total;i++){
        wasm_import_t imp={0};wasm_runtime_get_import_type(module,i,&imp);
        if(imp.kind!=WASM_IMPORT_EXPORT_KIND_FUNC || !imp.linked || !imp.u.func_type)return false;
        unsigned n=!strcmp(imp.name,"ui_number")?1:3;
        if(wasm_func_type_get_param_count(imp.u.func_type)!=n || wasm_func_type_get_result_count(imp.u.func_type))return false;
        for(unsigned j=0;j<n;j++)if(wasm_func_type_get_param_valkind(imp.u.func_type,j)!=WASM_I32)return false;
    }
    return true;
}
static wasm_function_inst_t function(const char *symbol,unsigned params)
{
    wasm_function_inst_t f=wasm_runtime_lookup_function(instance,symbol);
    if (!f || wasm_func_get_param_count(f,instance)!=params ||
        wasm_func_get_result_count(f,instance)!=0) return NULL;
    if (params) {
        wasm_valkind_t kinds[2];
        wasm_func_get_param_types(f,instance,kinds);
        if(kinds[0]!=WASM_I32 || kinds[1]!=WASM_I32) return NULL;
    }
    return f;
}
static bool call(wasm_function_inst_t f,unsigned argc,uint32_t *args)
{
    wasm_runtime_set_instruction_count_limit(env,60000);
    int64_t began=esp_timer_get_time();
    bool ok=wasm_runtime_call_wasm(env,f,argc,args);
    last_call_us=esp_timer_get_time()-began;
    if(ok)return true;
    snprintf(view.error,sizeof(view.error),"%.90s", wasm_runtime_get_exception(instance) ?: N_("App stopped"));
    return false;
}
void guest_vm_close(void)
{
    if(live && !view.error[0]) call(stop,0,NULL);
    live=false;
    if(env) wasm_runtime_destroy_exec_env(env);
    if(instance) wasm_runtime_deinstantiate(instance);
    if(module) wasm_runtime_unload(module);
    env=NULL; instance=NULL; module=NULL;
    if(pool) { wasm_runtime_destroy(); free(pool); pool=NULL; }
}
bool guest_vm_open(uint8_t *data,size_t len,unsigned pages,guest_view_t *out)
{
    guest_vm_close();
    view=(guest_view_t){0};
    if(!guest_profile(data,len,pages)) {
        snprintf(view.error,sizeof(view.error),"%s",N_("Unsupported or invalid Daylight ABI 1 module")); goto finish;
    }
    const size_t pool_size=1536*1024;
    pool=heap_caps_malloc(pool_size,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
    RuntimeInitArgs cfg={0};
    cfg.mem_alloc_type=Alloc_With_Pool;
    cfg.mem_alloc_option.pool.heap_buf=pool;
    cfg.mem_alloc_option.pool.heap_size=pool_size;
    cfg.native_module_name="daylight_v1"; cfg.native_symbols=imports; cfg.n_native_symbols=2;
    if(!pool || !wasm_runtime_full_init(&cfg)) {
        free(pool); pool=NULL; snprintf(view.error,sizeof(view.error),"%s",N_("Runtime memory unavailable")); goto finish;
    }
    module=wasm_runtime_load(data,len,view.error,sizeof(view.error));
    if(!module) goto finish;
    if(!linked_imports()){snprintf(view.error,sizeof(view.error),"%s",N_("Unsupported app import type"));goto finish;}
    instance=wasm_runtime_instantiate(module,8192,0,view.error,sizeof(view.error));
    if(!instance) goto finish;
    env=wasm_runtime_create_exec_env(instance,8192);
    start=function("dl_start",0); event=function("dl_event",2); stop=function("dl_stop",0);
    if(!env || !start || !event || !stop) {
        snprintf(view.error,sizeof(view.error),"%s",N_("Missing Daylight ABI function")); goto finish;
    }
    live=call(start,0,NULL);
finish:
    *out=view;
    if(!live) guest_vm_close();
    return live;
}
bool guest_vm_press(guest_view_t *out)
{
    uint32_t args[2]={1,(uint32_t)view.action};
    bool ok=live && call(event,2,args);
    *out=view;
    if(!ok) guest_vm_close();
    return ok;
}


// Closed finite computation with no imports. The reference workload performs
// 100,000 decrements, larger than the same 60,000-instruction production budget.
bool guest_vm_budget_check(unsigned *elapsed_ms)
{
    uint8_t workload[]={
        0x00,0x61,0x73,0x6d,0x01,0x00,0x00,0x00,0x01,0x09,0x02,0x60,0x00,0x00,0x60,0x02,
        0x7f,0x7f,0x00,0x03,0x04,0x03,0x00,0x01,0x00,0x05,0x04,0x01,0x01,0x01,0x01,0x07,
        0x2a,0x04,0x06,0x6d,0x65,0x6d,0x6f,0x72,0x79,0x02,0x00,0x08,0x64,0x6c,0x5f,0x73,
        0x74,0x61,0x72,0x74,0x00,0x00,0x08,0x64,0x6c,0x5f,0x65,0x76,0x65,0x6e,0x74,0x00,
        0x01,0x07,0x64,0x6c,0x5f,0x73,0x74,0x6f,0x70,0x00,0x02,0x0a,0x1e,0x03,0x16,0x01,
        0x01,0x7f,0x41,0xa0,0x8d,0x06,0x21,0x00,0x03,0x40,0x20,0x00,0x41,0x01,0x6b,0x22,
        0x00,0x0d,0x00,0x0b,0x0b,0x02,0x00,0x0b,0x02,0x00,0x0b,
    };
    guest_view_t result;
    last_call_us=0;
    bool opened=guest_vm_open(workload,sizeof(workload),1,&result);
    *elapsed_ms=(unsigned)((last_call_us+999)/1000);
    bool limited=!opened && strstr(result.error,"instruction limit exceeded")!=NULL;
    guest_vm_close();
    return limited;
}
