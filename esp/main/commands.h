#pragma once
#include <stdbool.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include "joint6.h"
#include "gear_wire.h"

// Only canonical commands are allowed through. Never rely on substring dispatch.
static bool command_ok(const char *s) {
    size_t n = strlen(s);
    if (j6_query(s,n)) return true;
    if (*s == 'J') return j6_parse(s,n,NULL);
    if (n > 62) return false; // Preserve the original limit on legacy commands.
    if (!strncmp(s,"#GEAR",5)) return gear_parse_write(s,n,NULL,NULL);
    static const char *const names[]={
        "#GETJPOS","#GETLPOS","!STOP","!START","!DISABLE","!HOME","!RESET",
        "#CMDMODE 1","#CMDMODE 2","#CMDMODE 3",
        "?REF","?GEAR","?STATE","?J6DIAG","?J6DCE","?J6LOG"
    };
    for (unsigned i=0;i<sizeof(names)/sizeof(names[0]);++i)
        if (!strcmp(s,names[i])) return true;
    if (!*s || !strchr("&>@",*s)) return false;
    bool cart = *s++=='@';
    const double lo[]={-170,-73,35,-180,-120,-720,0};
    const double hi[]={170,90,180,180,120,720,100};
    for(int i=0;i<7;i++) {
        const char *start=s;
        if(*s=='-') ++s;
        if(!(*s>='0' && *s<='9')) return false;
        while(*s>='0' && *s<='9') ++s;
        if(*s=='.'){
            ++s; const char *p=s;
            while(*s>='0' && *s<='9') ++s;
            if(s==p || s-p>3) return false;
        }
        if(s-start>9) return false;
        double value=strtod(start,NULL);
        if(!isfinite(value)) return false;
        if(cart && i<6){ if(fabs(value)>(i<3 ? 1000 : 360)) return false; }
        else if(value<lo[i] || value>hi[i] || (i==6 && value<=0)) return false;
        if(!*s) return i>=5;
        if(*s++!=',') return false;
    }
    return false;
}

// During either OTA, the normal console may only request a stop or disable.
// Authorization, frame length and session ownership are checked at the socket.
static bool command_allowed(const char *s, bool maintenance) {
    return (!maintenance || !strcmp(s,"!STOP") || !strcmp(s,"!DISABLE")) && command_ok(s);
}
