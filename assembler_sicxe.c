#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <errno.h>
#include <limits.h>

/* 한 줄의 어셈블리 코드와 위치(LOC), 변환 결과(Object Code)를 저장한다. */
typedef struct {
    char label[32], opcode[32], operand[64];
    int loc;                 /* 해당 줄의 시작 주소(LOCCTR 값) */
    char objcode[256];      /* Pass 2에서 생성한 16진수 Object Code */
} Line;

/* SYMTAB에는 Label 이름과 해당 Label이 시작하는 주소를 저장한다. */
typedef struct {
    char symbol[32];
    int address;
} Symbol;

/* OPTAB의 각 항목은 니모닉, 기계어 Opcode, 기본 명령어 길이를 갖는다. */
typedef struct {
    char mnemonic[12];
    int code;
    int format;
} Opcode;

/* 명령어 이름을 Opcode 및 기본 Format과 연결하는 OPTAB이다. */
static Opcode optab[] = {
    {"LDA",0x00,3},{"STA",0x0C,3},{"STL",0x14,3},{"LDX",0x04,3},{"STX",0x10,3},
    {"ADD",0x18,3},{"SUB",0x1C,3},{"COMP",0x28,3},{"JEQ",0x30,3},
    {"J",0x3C,3},{"JSUB",0x48,3},{"RSUB",0x4C,3},{"TIX",0x2C,3},
    {"TD",0xE0,3},{"RD",0xD8,3},{"WD",0xDC,3},{ "",0,0 }
};

/* prog/symtab은 입력 줄과 심볼을 저장하고, prog_n/sym_n은 등록된 개수를 센다. */
static Line prog[500];
static Symbol symtab[500];

static int prog_n=0, sym_n=0;

/* startAddr는 START 주소, baseAddr는 현재 BASE 기준 주소다. */
static int startAddr=0, baseAddr=0;
/* auto_fmt4[i]는 i번째 명령어의 자동 확장 여부, programEnd는 프로그램 끝 주소다. */
static unsigned char auto_fmt4[500];
static int programEnd=0;

/* 입력 줄의 개행 제거, 대문자 통일, Opcode/SYMTAB 검색에 쓰는 도우미 함수들이다. */
static void rstrip(char*s){int n=strlen(s);while(n>0&&(s[n-1]=='\n'||s[n-1]=='\r'))s[--n]=0;}
static void up(char*s){for(;*s;++s)*s=(char)toupper((unsigned char)*s);}
static unsigned mask_opcode(unsigned code){return (code & 0xFC);}
static Opcode* find_op(const char*m){for(int i=0;optab[i].format!=0;++i)if(strcmp(optab[i].mnemonic,m)==0)return &optab[i];return NULL;}
static int find_sym(const char*name){for(int i=0;i<sym_n;i++)if(strcmp(symtab[i].symbol,name)==0)return symtab[i].address;return -1;}
static int is_directive(const char*op){

    const char*d[]={"START","END","WORD","BYTE","RESW","RESB","BASE",NULL};
    for(int i=0;d[i];++i) if(strcmp(op,d[i])==0) return 1;
    return 0;
}

/* 피연산자가 유효한 10진수인지 확인하고 long 값으로 변환한다. */
static int parse_decimal(const char *s, long *value){
    char *end;
    if(!*s) return 0;
    errno=0;
    long v=strtol(s,&end,10);
    if(errno==ERANGE || *end!=0) return 0;
    *value=v;
    return 1;
}

/* 심볼은 SYMTAB에 대문자로 저장하므로 검색할 이름도 대문자로 바꾼다. */
static int lookup_symbol(const char *name){
    char key[64];
    snprintf(key,sizeof(key),"%s",name);
    up(key);
    return find_sym(key);
}

/* 지시어가 차지하는 바이트 수를 계산해 Pass 1의 LOCCTR에 반영한다. */
static int directive_bytes(const Line *L){
    if(strcmp(L->opcode,"WORD")==0) return 3;
    /* RESW는 워드 개수×3, RESB는 바이트 개수만큼 공간을 예약한다. */
    if(strcmp(L->opcode,"RESW")==0 || strcmp(L->opcode,"RESB")==0){
        long n;
        if(!parse_decimal(L->operand,&n) || n<0 || n>INT_MAX/3){
            fprintf(stderr,"[ERROR] Invalid reservation size: %s\n",L->operand);
            exit(1);
        }
        return (int)(strcmp(L->opcode,"RESW")==0 ? 3*n : n);
    }
    /* BYTE는 C형 문자열 길이 또는 X형 16진수 두 자리당 1바이트로 계산한다. */
    if(strcmp(L->opcode,"BYTE")==0){
        const char *p=L->operand;
        size_t n=strlen(p);
        if(n>=3 && p[1]=='\'' && p[n-1]=='\''){
            if(toupper((unsigned char)p[0])=='C') return (int)n-3;
            if(toupper((unsigned char)p[0])=='X'){
                if((n-3)%2){
                    fprintf(stderr,"[ERROR] Odd hex digits in BYTE: %s\n",p);
                    exit(1);
                }
                return ((int)n-3)/2;
            }
        }
        fprintf(stderr,"[ERROR] Invalid BYTE: %s\n",p);
        exit(1);
    }
    return 0;
}

/* 3→4바이트로 확장된 명령어를 반영해 모든 LOC와 SYMTAB 주소를 다시 계산한다. */
static void rebuild_locations(void){
    /* loc는 재계산 중인 LOCCTR이며, 각 줄을 처리하면서 증가한다. */
    int loc=startAddr;
    /* 앞에서 늘어난 명령어 길이가 뒤에 나오는 Label의 주소에도 영향을 준다. */
    for(int i=0;i<prog_n;i++){
        Line *L=&prog[i];
        if(strcmp(L->opcode,"START")==0){
            L->loc=loc;
            continue;
        }
        L->loc=loc;
        if(L->label[0]){
            for(int j=0;j<sym_n;j++){
                if(strcmp(symtab[j].symbol,L->label)==0){
                    symtab[j].address=loc;
                    break;
                }
            }
        }
        /* 명시적 + 또는 자동 확장된 명령어는 4바이트로 센다. */
        int is_plus=L->opcode[0]=='+';
        const char *op=is_plus ? L->opcode+1 : L->opcode;
        if(find_op(op)) loc+=(is_plus || auto_fmt4[i]) ? 4 : 3;
        else loc+=directive_bytes(L);
    }
    programEnd=loc;
}

/* 외부 참조 후보인지 확인하기 위해 피연산자가 심볼 이름 형식인지 검사한다. */
static int valid_symbol(const char *name){
    if(!isalpha((unsigned char)*name) && *name!='_') return 0;
    for(;*name;name++)
        if(!isalnum((unsigned char)*name) && *name!='_') return 0;
    return 1;
}

/* PC-relative → Base-relative → Format 4 순서로 형식을 선택한다.
   확장 때문에 뒤쪽 주소가 달라질 수 있어 변경이 없어질 때까지 반복한다. */
static void choose_formats(void){
    /* iteration은 명령어 길이 변경에 따른 주소 재계산 횟수를 나타낸다. */
    for(int iteration=0;iteration<=prog_n;iteration++){
        rebuild_locations();
        /* BASE가 별도로 없으면 프로그램 시작 주소를 기준으로 사용한다. */
        int currentBase=startAddr;
        int changed=0;
        /* currentBase는 여기까지 적용된 BASE 값, changed는 이번 반복의 확장 발생 여부다. */
        for(int i=0;i<prog_n;i++){
            Line *L=&prog[i];
            if(strcmp(L->opcode,"BASE")==0){
                int addr=lookup_symbol(L->operand);
                currentBase=addr>=0 ? addr : 0;
                continue;
            }
            /* 이미 Format 4인 명령어와 RSUB, 지시어는 형식 선택을 건너뛴다. */
            if(L->opcode[0]=='+' || auto_fmt4[i] ||
               strcmp(L->opcode,"RSUB")==0 || !find_op(L->opcode)) continue;
            char operand[64];
            snprintf(operand,sizeof(operand),"%s",L->operand);
            if(operand[0]=='#' || operand[0]=='@')
                memmove(operand,operand+1,strlen(operand));
            char *comma=strchr(operand,',');
            if(comma) *comma=0;
            long numeric;
            /* #숫자는 12비트에 담을 수 있는지, 심볼은 상대 변위를 계산한다. */
            if(L->operand[0]=='#' && parse_decimal(operand,&numeric)){
                if(numeric>=-2048 && numeric<=4095) continue;
            }else{
                int target=lookup_symbol(operand);
                if(target<0){
                    if(valid_symbol(operand) && !parse_decimal(operand,&numeric)){
                        auto_fmt4[i]=1;
                        changed=1;
                        continue;
                    }
                    if(!parse_decimal(operand,&numeric)) numeric=0;
                    target=(int)numeric;
                }
                /* relative는 다음 명령어 기준, fromBase는 BASE 기준의 변위다. */
                long relative=(long)target-(L->loc+3);
                long fromBase=(long)target-currentBase;
                if((relative>=-2048 && relative<=2047) ||
                   (fromBase>=0 && fromBase<=4095)) continue;
            }
            /* PC와 BASE가 모두 불가능하면 4바이트로 확장한다. */
            auto_fmt4[i]=1;
            changed=1;
        }
        if(!changed) return;
    }
    fprintf(stderr,"[ERROR] Format selection did not converge\n");
    exit(1);
}

/* Pass 1: ASM을 한 줄씩 읽어 명령어 위치(LOC)와 Label 주소(SYMTAB)를 기록한다. */
static void pass1(FILE*fp){
    /* line에는 읽은 원문을, loc에는 현재 줄에 할당할 주소를 유지한다. */
    char line[256]; int loc=0;
    while(fgets(line,sizeof(line),fp)){
        rstrip(line);
        char *start=line;
        while(isspace((unsigned char)*start)) start++;
        if(*start=='.' || *start==0) continue;

        /* 공백으로 필드를 나누고, 두 번째 필드가 명령어면 첫 번째는 Label로 본다. */
        char t1[32]="",t2[32]="",t3[64]="";
        int n=sscanf(line,"%31s %31s %63[^\n]",t1,t2,t3);
        if(n<=0) continue;

        if(prog_n>=500){
            fprintf(stderr,"[ERROR] Too many program lines\n");
            exit(1);
        }
        Line *L=&prog[prog_n];
        memset(L,0,sizeof(Line));

        char upper1[32],upper2[32];
        strcpy(upper1,t1); strcpy(upper2,t2);
        up(upper1); up(upper2);

        int hasLabel=0;
        if(n>=2 && (find_op(upper2) || is_directive(upper2) || (upper2[0]=='+' && find_op(upper2+1)))){
            strcpy(L->label,t1);
            strcpy(L->opcode,upper2);
            if(n==3){ rstrip(t3); strcpy(L->operand,t3); }
            hasLabel=1;
        }else{
            strcpy(L->label,"");
            strcpy(L->opcode,upper1);
            if(n>=2) strcpy(L->operand,t2);
            if(n==3) strcpy(L->operand,t3);
            up(L->opcode);
        }

        /* BYTE 문자열처럼 공백이 포함된 피연산자도 원문에서 다시 읽는다. */
        char *raw=line;
        for(int token=0;token<(hasLabel?2:1);token++){
            while(isspace((unsigned char)*raw)) raw++;
            while(*raw && !isspace((unsigned char)*raw)) raw++;
        }
        while(isspace((unsigned char)*raw)) raw++;
        size_t rawlen=strlen(raw);
        while(rawlen && isspace((unsigned char)raw[rawlen-1])) raw[--rawlen]=0;
        if(rawlen>=sizeof(L->operand)){
            fprintf(stderr,"[ERROR] Operand too long: %s\n",raw);
            exit(1);
        }
        strcpy(L->operand,raw);

        /* START의 피연산자는 16진수 시작 주소이며, 이때 LOCCTR를 초기화한다. */
        if(strcmp(L->opcode,"START")==0){
            startAddr=(int)strtol(L->operand,NULL,16);
            baseAddr=startAddr;
            loc=startAddr; L->loc=loc; prog_n++; continue;
        }

        L->loc=loc;

        /* Label이 있으면 현재 LOC를 등록하고 중복 심볼은 오류 처리한다. */
        if(hasLabel && strlen(L->label)>0){
            up(L->label);
            if(find_sym(L->label)!=-1){
                fprintf(stderr,"[ERROR] Duplicate symbol: %s\n",L->label);
                exit(1);
            }
            if(sym_n>=500){
                fprintf(stderr,"[ERROR] Too many symbols\n");
                exit(1);
            }
            strcpy(symtab[sym_n].symbol,L->label);
            symtab[sym_n].address=loc; sym_n++;
        }

        /* fmt4는 명시적인 + 여부이며, opbuf는 +를 뺀 명령어 이름이다. */
        int fmt4=(L->opcode[0]=='+');

        char opbuf[32]; strcpy(opbuf,fmt4?L->opcode+1:L->opcode);

        /* 실제 명령어는 3/4바이트, 지시어는 directive_bytes() 결과만큼 증가한다. */
        if(find_op(opbuf)){
            loc += fmt4?4:3;
        }

        else{
            loc+=directive_bytes(L);
        }

        prog_n++;
    }
    /* 앞에서 계산한 SYMTAB을 바탕으로 주소지정방식 및 최종 LOC를 확정한다. */
    choose_formats();
}

/* BYTE C'...'는 문자 바이트를, X'...'는 16진수 문자열을 Object Code로 만든다. */
static void byte_to_hex(char*out,const char*oprd){
    if(toupper((unsigned char)oprd[0])=='C' && oprd[1]=='\''){
        const unsigned char*s=(const unsigned char*)oprd+2;
        const char*q=strrchr(oprd,'\''); char*w=out;
        for(const unsigned char*p=s;(const char*)p<q;++p){ sprintf(w,"%02X",*p); w+=2; }
        *w=0;
    }else if(toupper((unsigned char)oprd[0])=='X' && oprd[1]=='\''){
        int n=(int)strlen(oprd)-3; strncpy(out,oprd+2,n); out[n]=0; up(out);
    }else out[0]=0;
}

/* Pass 2: Pass 1에서 정해진 주소를 이용해 명령어별 Object Code를 만든다. */
static void pass2(void){
    baseAddr=startAddr;
    /* BASE 지정은 Pass 2 진행 중 갱신되므로 시작 주소로 초기화한다. */
    for(int i=0;i<prog_n;i++){

        Line*L=&prog[i]; L->objcode[0]=0; if(L->opcode[0]==0) continue;

        /* BYTE/WORD만 Object Code를 만들고 예약/제어 지시어는 비워 둔다. */
        if(is_directive(L->opcode)){
            if(strcmp(L->opcode,"BYTE")==0) byte_to_hex(L->objcode,L->operand);
            else if(strcmp(L->opcode,"WORD")==0) sprintf(L->objcode,"%06X",atoi(L->operand)&0xFFFFFF);
            else if(strcmp(L->opcode,"BASE")==0){
                int addr=lookup_symbol(L->operand);
                baseAddr=addr>=0 ? addr : 0;
                if(addr<0) fprintf(stderr,"[WARNING] Undefined BASE symbol: %s\n",L->operand);
            }
            continue;
        }

        int fmt4=(L->opcode[0]=='+' || auto_fmt4[i]);

        char realop[32]; strcpy(realop,L->opcode[0]=='+'?L->opcode+1:L->opcode);
        Opcode*O=find_op(realop); if(!O) continue;

        /* RSUB는 피연산자가 없으므로 주소 부분을 0으로 채운다. */
        if(strcmp(realop,"RSUB")==0){
            unsigned top=(mask_opcode(O->code)|0x3);
            unsigned val=fmt4 ? ((top<<24)|0x100000) : (top<<16);
            sprintf(L->objcode,fmt4?"%08X":"%06X",val); continue;
        }

        /* 기본 n=i=1; @는 간접(n=1,i=0), #는 즉시(n=0,i=1)로 변경한다. */
        unsigned ni=0x3, xbpe=0, disp=0;
        /* ni는 n/i 비트, xbpe는 주소지정 플래그, disp는 12/20비트 주소 필드 값이다. */
        char opr[64]; strcpy(opr,L->operand);
        if(opr[0]=='@'){ ni=0x2; memmove(opr,opr+1,strlen(opr)); }
        else if(opr[0]=='#'){ ni=0x1; memmove(opr,opr+1,strlen(opr)); }

        /* ,X가 붙으면 x비트를 설정하며, 주소 조회에서는 ,X를 제거한다. */
        int indexed=0; char*comma=strchr(opr,','); if(comma){ *comma=0; indexed=1; }

        /* #숫자는 숫자 자체를, 심볼은 SYMTAB 주소를 target으로 사용한다.
           미정의 심볼은 과제 지침에 따라 target을 0으로 둔다. */
        long number=0;
        int is_number=parse_decimal(opr,&number);
        int immediate_number=(ni==0x1 && is_number);
        long target=0;
        /* immediate_number는 #숫자 여부, target은 인코딩에 사용할 주소 또는 즉시값이다. */
        if(immediate_number){
            target=number;
        }else{
            int addr=lookup_symbol(opr);
            if(addr>=0) target=addr;
            else if(is_number) target=number;
            else fprintf(stderr,"[WARNING] Undefined symbol: %s\n",opr);
        }

        if(indexed) xbpe|=0x8;
        /* Format 4는 e=1, 20비트 주소를 사용해 총 8자리 16진수를 만든다. */
        if(fmt4){
            xbpe|=0x1;
            disp=(unsigned)target&0xFFFFF;
            unsigned top=mask_opcode(O->code)|ni;
            unsigned val=(top<<24)|(xbpe<<20)|disp;
            sprintf(L->objcode,"%08X",val);
        }else{
            /* Format 3의 #숫자는 직접 담고, 나머지는 PC → BASE 순서로 변위를 구한다. */
            if(immediate_number){
                disp=(unsigned)target&0xFFF;
            }else{
                /* relative/fromBase는 각각 PC-relative와 Base-relative 변위다. */
                long relative=target-(L->loc+3);
                long fromBase=target-baseAddr;
                if(relative>=-2048 && relative<=2047){
                    xbpe|=0x2;
                    disp=(unsigned)relative&0xFFF;
                }else if(fromBase>=0 && fromBase<=4095){
                    xbpe|=0x4;
                    disp=(unsigned)fromBase&0xFFF;
                }else{
                    fprintf(stderr,"[ERROR] Address not encodable at %04X: %s\n",L->loc,L->operand);
                    exit(1);
                }
            }
            /* Opcode·n/i, xbpe, 12비트 disp를 해당 비트 위치로 옮겨 결합한다. */
            unsigned top=mask_opcode(O->code)|ni;
            unsigned val=(top<<16)|(xbpe<<12)|disp;
            sprintf(L->objcode,"%06X",val);
        }

    }
}

/* Pass 1에서 완성한 심볼 이름과 주소를 출력한다. */
static void print_tables(void){
    printf("=== SYMTAB (%d) ===\n",sym_n);
    for(int i=0;i<sym_n;i++)
        printf("%-10s %04X\n",symtab[i].symbol,symtab[i].address);
    printf("\n");
}
/* 입력 순서대로 각 줄의 LOC와 Object Code를 표로 보여준다. */
static void print_result(void){
    printf("===============================================================\n");
    printf("Line | Label     | Opcode | Operand        | LOC  | ObjectCode\n");
    printf("---------------------------------------------------------------\n");
    for(int i=0;i<prog_n;i++){
        printf("%4d | %-9s | %-6s | %-14s | %04X | %-10s\n",
            i+1, prog[i].label, prog[i].opcode, prog[i].operand, prog[i].loc, prog[i].objcode);
    }
    printf("===============================================================\n");
}

/* 누적한 Object Code를 시작 주소·바이트 수와 함께 T Record로 출력한다. */
static void flush_text(int start, int size, const char *code){
    if(size>0) printf("T^%06X^%02X^%s\n",start,size,code);
}

/* 미정의 심볼 참조의 수정 위치와 필드 길이를 M Record로 기록한다. */
static void print_modifications(void){
    for(int i=0;i<prog_n;i++){
        Line *L=&prog[i];
        /* word/fmt4는 각각 24비트 WORD와 20비트 Format 4 수정 대상 여부다. */
        int word=strcmp(L->opcode,"WORD")==0;
        int fmt4=L->opcode[0]=='+' || auto_fmt4[i];
        if(!word && !fmt4) continue;
        if(!word && strcmp(L->opcode,"+RSUB")==0) continue;

        char operand[64];
        snprintf(operand,sizeof(operand),"%s",L->operand);
        if(operand[0]=='#' || operand[0]=='@')
            memmove(operand,operand+1,strlen(operand));
        char *comma=strchr(operand,',');
        if(comma) *comma=0;
        up(operand);
        /* Format 4의 주소 필드는 시작 LOC+1, 길이 05(20비트)이다.
           WORD는 시작 LOC부터 길이 06(24비트)를 수정한다. */
        if(valid_symbol(operand) && lookup_symbol(operand)<0){
            printf("M^%06X^%02X^+%s\n",L->loc+(word?0:1),word?6:5,operand);
        }
    }
}

/* 변환된 Object Code를 모아 H/T/M/E 순서로 Object Program을 출력한다. */
static void print_object_program(void){
    const char *name="";
    if(prog_n && strcmp(prog[0].opcode,"START")==0) name=prog[0].label;
    printf("\n=== OBJECT PROGRAM ===\n");
    /* H에는 프로그램 이름, 시작 주소, 전체 길이를 기록한다. */
    printf("H^%-6.6s^%06X^%06X\n",name,startAddr,programEnd-startAddr);

    /* 연속한 Object Code를 T에 누적하고, 30바이트 초과 또는 주소 단절 시 끊는다.
       RESW/RESB는 코드가 없으므로 다음 코드의 주소가 벌어지면 새 T가 시작된다. */
    /* text는 최대 30바이트의 16진수 코드, textStart/textBytes는 시작 주소와 누적 크기다. */
    char text[61]="";
    int textStart=0, textBytes=0;
    for(int i=0;i<prog_n;i++){
        Line *L=&prog[i];
        /* bytes는 현재 줄의 코드 크기, used는 T Record에 이미 옮긴 바이트 수다. */
        int bytes=(int)strlen(L->objcode)/2;
        int used=0;
        while(used<bytes){
            int address=L->loc+used;
            if(textBytes>0 && (address!=textStart+textBytes || textBytes==30)){
                flush_text(textStart,textBytes,text);
                text[0]=0;
                textBytes=0;
            }
            if(textBytes==0) textStart=address;
            int copy=bytes-used;
            if(copy>30-textBytes) copy=30-textBytes;
            memcpy(text+textBytes*2,L->objcode+used*2,(size_t)copy*2);
            textBytes+=copy;
            text[textBytes*2]=0;
            used+=copy;
        }
    }
    flush_text(textStart,textBytes,text);
    /* T를 모두 출력한 뒤 미정의 심볼의 수정 정보(M)를 붙인다. */
    print_modifications();

    /* E는 END의 시작 심볼 주소를 사용하고, 없으면 START 주소를 사용한다. */
    /* exec는 E Record에 넣을 실행 시작 주소로, 기본값은 START 주소다. */
    int exec=startAddr;
    for(int i=0;i<prog_n;i++){
        if(strcmp(prog[i].opcode,"END")==0 && prog[i].operand[0]){
            int addr=lookup_symbol(prog[i].operand);
            if(addr>=0) exec=addr;
            break;
        }
    }
    printf("E^%06X\n",exec);
}

/* 실행 순서: 파일 열기 → Pass 1 → SYMTAB 출력 → Pass 2 → 결과표 → H/T/M/E 출력 */
int main(void){
    FILE*fp=fopen("input.asm","r");
    if(!fp){ fprintf(stderr,"input.asm not found\n"); return 1; }
    pass1(fp); fclose(fp);

    print_tables();
    pass2();

    print_result();
    print_object_program();
    return 0;
}
