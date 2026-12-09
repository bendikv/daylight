#include "programs.h"
#include "lang.h"
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

static const program_form_t forms[]={
    {"Expression: + - * / % and parentheses","(12 + 8) * 3",{"Calculate"}},
    {"Enter value, source and target units","32 F C",{"Convert","Units"}},
};
bool calculators_form(unsigned id,program_form_t *f)
{
    if(id<41 || id>42)return false;
    *f=forms[id-41];return true;
}
typedef struct {const char *p; bool ok; unsigned depth;} expr_t;
static double sum(expr_t *e);
static void space(expr_t *e){while(isspace((unsigned char)*e->p))e->p++;}
static double atom(expr_t *e)
{
    space(e);
    if(++e->depth>24){e->ok=false;return 0;}
    double v=0;
    if(*e->p=='('){e->p++;v=sum(e);space(e);if(*e->p==')')e->p++;else e->ok=false;}
    else if(*e->p=='-' || *e->p=='+'){bool neg=*e->p++=='-';v=atom(e)*(neg?-1:1);}
    else {char *end;v=strtod(e->p,&end);if(end==e->p)e->ok=false;e->p=end;}
    space(e);if(*e->p=='%'){v/=100;e->p++;} e->depth--;
    return v;
}
static double product(expr_t *e)
{
    double x=atom(e);space(e);
    while(e->ok && (*e->p=='*'||*e->p=='/')){char op=*e->p++;double y=atom(e);x=op=='*'?x*y:x/y;space(e);}
    return x;
}
static double sum(expr_t *e)
{
    double x=product(e);space(e);
    while(e->ok && (*e->p=='+'||*e->p=='-')){char op=*e->p++;double y=product(e);x+=op=='+'?y:-y;space(e);}
    return x;
}
typedef struct {const char *name; int dim; double scale, offset;} unit_t;
static const unit_t units[]={
    {"mm",1,.001,0},{"cm",1,.01,0},{"m",1,1,0},{"km",1,1000,0},{"in",1,.0254,0},{"ft",1,.3048,0},{"mi",1,1609.344,0},
    {"g",2,.001,0},{"kg",2,1,0},{"lb",2,.45359237,0},{"oz",2,.028349523125,0},
    {"C",3,1,0},{"F",3,5./9.,-32.*5./9.},{"K",3,1,-273.15},
    {"ml",4,.001,0},{"L",4,1,0},{"m2",5,1,0},{"ft2",5,.09290304,0},{"ha",5,10000,0},
    {"m/s",6,1,0},{"km/h",6,1./3.6,0},{"mph",6,.44704,0}
};
static const unit_t *unit(const char *s)
{
    for(unsigned i=0;i<sizeof(units)/sizeof(*units);i++)if(!strcasecmp(units[i].name,s))return &units[i];
    return NULL;
}
static bool respond(program_data_t *d,const char *fmt,...)
{
    va_list a;va_start(a,fmt);vsnprintf(d->result,sizeof(d->result),fmt,a);va_end(a);return true;
}
bool calculators_run(unsigned id,unsigned action,program_data_t *d)
{
    char a[32],b[32],extra;double x;
    const char *s=d->text;
    switch(id){
    case 41:{
        expr_t e={s,true,0};double value=sum(&e);
        if(e.ok && !*e.p && isfinite(value))return respond(d,"%.150s = %.12g",s,value);
        break;
    }
    case 42:{
        if(action==1)return respond(d,"mm cm m km in ft mi\ng kg lb oz\nC F K\nml L\nm2 ft2 ha\nm/s km/h mph");
        if(sscanf(s,"%lf %31s %31s %c",&x,a,b,&extra)!=3 || !isfinite(x))break;
        const unit_t *from=unit(a),*to=unit(b); if(!from || !to || from->dim!=to->dim)break;
        double result=(x*from->scale+from->offset-to->offset)/to->scale;
        if(!isfinite(result))return respond(d,"%s",tr("Out of range"));
        return respond(d,"%.10g %s",result,to->name);
    }
    }
    return respond(d,"%s",tr("Check the input format and values."));
}
bool calculators_selftest(char *out,size_t size)
{
    const char *expect[]={"= 60","0 C"};
    program_data_t d={0};
    for(unsigned i=0;i<2;i++){
        strcpy(d.text,forms[i].example);calculators_run(41+i,0,&d);
        if(!strstr(d.result,expect[i])){snprintf(out,size,"Calculator %u regression",41+i);return false;}
    }
    snprintf(out,size,"expression and conversion fixtures");return true;
}

size_t calculator_unit_count(void)
{
    return sizeof(units) / sizeof(units[0]);
}
const char *calculator_unit_name(size_t index)
{
    return index < calculator_unit_count() ? units[index].name : "";
}
const char *calculator_unit_fullname(size_t index)
{
    static const char *const labels[]={
        N_("Millimeters"),N_("Centimeters"),N_("Meters"),N_("Kilometers"),N_("Inches"),N_("Feet"),N_("Miles"),
        N_("Grams"),N_("Kilograms"),N_("Pounds"),N_("Ounces"),N_("Celsius"),N_("Fahrenheit"),N_("Kelvin"),
        N_("Milliliters"),N_("Liters"),N_("Square meters"),N_("Square feet"),N_("Hectares"),
        N_("Meters/second"),N_("Kilometers/hour"),N_("Miles/hour")
    };
    _Static_assert(sizeof(labels)/sizeof(labels[0])==sizeof(units)/sizeof(units[0]),"Each unit needs a label");
    return index<calculator_unit_count()?tr(labels[index]):"";
}
int calculator_unit_family(size_t index)
{
    return index < calculator_unit_count() ? units[index].dim : 0;
}
