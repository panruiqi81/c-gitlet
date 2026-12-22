#define _XOPEN_SOURCE 700
#include "gitlet.h"
#include <errno.h>
#include <stdint.h>
#include <unistd.h>
#include <limits.h>

#define ROOT "00000000"
#define INDEX STAGING_DIR "/index"
#define TRY(expr) do { if ((expr) < 0) return -1; } while (0)
#define CHECK(expr) do { if (!(expr)) return -1; } while (0)
#define same(a,b) (strcmp((a),(b)) == 0)

// 命令行每次只处理一个仓库。大型快照放在静态区，避免占满调用栈。
static Commit head, target, base;
static StagingArea stage;
static Path work[MAX_FILES];

static bool valid(const char *s, size_t limit) {
    return s && *s && strlen(s)<limit && !strpbrk(s,"\r\n");
}
static bool nameOK(const char *s, size_t limit) {
    return valid(s,limit) && !strpbrk(s,"/\\") && !same(s,".") && !same(s,"..")
        && !same(s,".gitlet") && !same(s,".git");
}
static bool idOK(const char *s) {
    return s && strlen(s)==8 && strspn(s,"0123456789abcdef")==8;
}
static void digest(const char *data, size_t n, char *out) {
    uint32_t h=5381;
    for (size_t i=0;i<n;i++) h=h*33+(unsigned char)data[i];
    sprintf(out,"%08lx",(unsigned long)h);
}
void computeHash(const char *s,char *out) { digest(s,strlen(s),out); }

bool fileExists(const char *p) {
    struct stat st;
    return !lstat(p,&st) && S_ISREG(st.st_mode);
}
static bool absent(const char *p) {
    struct stat st;
    return lstat(p,&st)<0 && errno==ENOENT;
}
int createDirectory(const char *p) {
    struct stat st;
    if (!mkdir(p,0755)) return 0;
    return !lstat(p,&st) && S_ISDIR(st.st_mode) ? 0 : -1;
}
int deleteFile(const char *p) { return unlink(p); }
void normalizePath(char *p) {
    for (;*p;p++) if (*p=='\\') *p='/';
}
int readFileContent(const char *p,char *data,size_t cap) {
    CHECK(fileExists(p));
    FILE *f=fopen(p,"rb");
    CHECK(f);
    size_t n=fread(data,1,cap,f);
    bool ok=fgetc(f)==EOF && !ferror(f);
    if (n<cap) data[n]=0;
    return fclose(f) || !ok ? -1 : (int)n;
}
// 先写同目录的临时文件，成功后再替换。
int writeFileContent(const char *p,const char *data,size_t n) {
    CHECK(absent(p) || fileExists(p));
    char tmp[PATH_MAX];
    CHECK(snprintf(tmp,sizeof tmp,"%s.tmpXXXXXX",p)<PATH_MAX);
    int fd=mkstemp(tmp);
    CHECK(fd>=0);
    FILE *f=fdopen(fd,"wb");
    if (!f) { close(fd); unlink(tmp); return -1; }
    bool ok=fwrite(data,1,n,f)==n;
    if (!fclose(f) && ok && !rename(tmp,p)) return 0;
    unlink(tmp);
    return -1;
}
int copyFile(const char *src,const char *dst) {
    struct stat st;
    CHECK(!lstat(src,&st) && S_ISREG(st.st_mode) && st.st_size<INT_MAX);
    size_t n=st.st_size;
    char *data=malloc(n+1);
    CHECK(data);
    int rc=readFileContent(src,data,n)==(int)n ? writeFileContent(dst,data,n) : -1;
    free(data);
    return rc;
}
static int join(char *out,const char *dir,const char *name) {
    return snprintf(out,PATH_MAX,"%s/%s",dir,name)<PATH_MAX ? 0 : -1;
}
int copyDirectory(const char *src,const char *dst) {
    char a[PATH_MAX],b[PATH_MAX];
    TRY(createDirectory(dst));
    CHECK(realpath(src,a) && realpath(dst,b));
    size_t len=strlen(a);
    CHECK(strncmp(a,b,len) || (b[len] && b[len]!='/'));
    DIR *d=opendir(src);
    CHECK(d);
    int rc=0;
    struct dirent *e;
    while ((e=readdir(d))) {
        if (same(e->d_name,".") || same(e->d_name,"..")) continue;
        struct stat st;
        if (join(a,src,e->d_name) || join(b,dst,e->d_name) || lstat(a,&st)
            || (S_ISDIR(st.st_mode)?copyDirectory(a,b):copyFile(a,b))) {
            rc=-1;
            break;
        }
    }
    closedir(d);
    return rc;
}
int getWorkingFiles(Path files[],int cap) {
    DIR *d=opendir(".");
    CHECK(d);
    int n=0;
    struct dirent *e;
    while ((e=readdir(d))) {
        if (!fileExists(e->d_name) || !nameOK(e->d_name,MAX_PATH_LEN)) continue;
        if (n==cap) { n=-1; break; }
        strcpy(files[n++],e->d_name);
    }
    closedir(d);
    return n;
}

static int blobFrom(const char *path,Blob *b) {
    int n=readFileContent(path,b->content,sizeof b->content);
    TRY(n);
    b->size=n;
    digest(b->content,n,b->hash);
    return 0;
}
int loadBlob(const char *id,Blob *b) {
    char p[PATH_MAX];
    CHECK(idOK(id));
    TRY(join(p,BLOBS_DIR,id));
    TRY(blobFrom(p,b));
    CHECK(same(b->hash,id));
    return 0;
}
int saveBlob(const Blob *b) {
    char p[PATH_MAX];
    CHECK(idOK(b->hash) && b->size<=sizeof b->content);
    TRY(join(p,BLOBS_DIR,b->hash));
    if (absent(p)) return writeFileContent(p,b->content,b->size);
    Blob old;
    TRY(loadBlob(b->hash,&old));
    CHECK(old.size==b->size && !memcmp(old.content,b->content,b->size));
    return 0;
}

// 文本记录以最后一个空格分隔文件名和对象 ID，保留文件名内的空格。
static int line(FILE *f,char *out,int cap) {
    char buf[1024];
    CHECK(fgets(buf,sizeof buf,f));
    buf[strcspn(buf,"\n")]=0;
    CHECK(valid(buf,cap));
    strcpy(out,buf);
    return 0;
}
static int pair(FILE *f,char *name,char *hash) {
    char buf[320];
    TRY(line(f,buf,sizeof buf));
    char *sep=strrchr(buf,' ');
    CHECK(sep && idOK(sep+1));
    *sep=0;
    CHECK(nameOK(buf,MAX_PATH_LEN));
    strcpy(name,buf);
    strcpy(hash,sep+1);
    return 0;
}
static int count(FILE *f) {
    char buf[16];
    TRY(line(f,buf,sizeof buf));
    CHECK(strspn(buf,"0123456789")==strlen(buf));
    long n=strtol(buf,NULL,10);
    return n>MAX_FILES ? -1 : (int)n;
}
static int parseCommit(FILE *f,Commit *c) {
    char t[32],*end;
    TRY(line(f,c->hash,sizeof c->hash));
    TRY(line(f,c->parent_hash,sizeof c->parent_hash));
    TRY(line(f,c->merge_parent_hash,sizeof c->merge_parent_hash));
    CHECK(idOK(c->hash) && idOK(c->parent_hash) && idOK(c->merge_parent_hash));
    TRY(line(f,c->message,sizeof c->message));
    TRY(line(f,t,sizeof t));
    c->timestamp=strtoll(t,&end,10);
    CHECK(!*end);
    c->file_count=count(f);
    TRY(c->file_count);
    for (int i=0;i<c->file_count;i++) TRY(pair(f,c->files[i],c->file_hashes[i]));
    return 0;
}
int loadCommit(const char *id,Commit *c) {
    char p[PATH_MAX];
    CHECK(idOK(id));
    TRY(join(p,COMMITS_DIR,id));
    FILE *f=fopen(p,"r");
    CHECK(f);
    int rc=parseCommit(f,c);
    fclose(f);
    return !rc && same(id,c->hash) ? 0 : -1;
}
static void snapshot(FILE *f,const Commit *c) {
    fprintf(f,"%s\n%s\n%s\n%lld\n%d\n",c->parent_hash,c->merge_parent_hash,
            c->message,(long long)c->timestamp,c->file_count);
    for (int i=0;i<c->file_count;i++) fprintf(f,"%s %s\n",c->files[i],c->file_hashes[i]);
}
static int finish(FILE *f) {
    int bad=ferror(f);
    return fclose(f) || bad ? -1 : 0;
}
int saveCommit(const Commit *c) {
    char p[PATH_MAX],*buf=NULL;
    size_t n=0;
    CHECK(idOK(c->hash));
    TRY(join(p,COMMITS_DIR,c->hash));
    FILE *f=open_memstream(&buf,&n);
    CHECK(f);
    fprintf(f,"%s\n",c->hash);
    snapshot(f,c);
    int rc=finish(f);
    if (!rc && absent(p)) rc=writeFileContent(p,buf,n);
    else if (!rc) {
        char *old=malloc(n+1);
        if (!old || readFileContent(p,old,n)!=(int)n || memcmp(buf,old,n)) rc=-1;
        free(old);
    }
    free(buf);
    return rc;
}
static int parseStage(FILE *f,StagingArea *s) {
    s->added_count=count(f);
    TRY(s->added_count);
    for (int i=0;i<s->added_count;i++) TRY(pair(f,s->added_files[i],s->added_hashes[i]));
    s->removed_count=count(f);
    TRY(s->removed_count);
    for (int i=0;i<s->removed_count;i++) {
        TRY(line(f,s->removed_files[i],MAX_PATH_LEN));
        CHECK(nameOK(s->removed_files[i],MAX_PATH_LEN));
    }
    return 0;
}
int loadStagingArea(StagingArea *s) {
    FILE *f=fopen(INDEX,"r");
    CHECK(f);
    int rc=parseStage(f,s);
    fclose(f);
    return rc;
}
int saveStagingArea(const StagingArea *s) {
    char *buf=NULL;
    size_t n=0;
    FILE *f=open_memstream(&buf,&n);
    CHECK(f);
    fprintf(f,"%d\n",s->added_count);
    for (int i=0;i<s->added_count;i++) fprintf(f,"%s %s\n",s->added_files[i],s->added_hashes[i]);
    fprintf(f,"%d\n",s->removed_count);
    for (int i=0;i<s->removed_count;i++) fprintf(f,"%s\n",s->removed_files[i]);
    int rc=finish(f);
    if (!rc) rc=writeFileContent(INDEX,buf,n);
    free(buf);
    return rc;
}

static int current(char *name) {
    int n=readFileContent(HEAD_FILE,name,MAX_BRANCH_NAME_LEN-1);
    TRY(n);
    name[n]=0;
    CHECK(nameOK(name,MAX_BRANCH_NAME_LEN));
    return 0;
}
static int branchIndex(bool show) {
    DIR *d=opendir(BRANCHES_DIR);
    CHECK(d);
    char active[MAX_BRANCH_NAME_LEN]={0};
    if (show) current(active);
    FILE *f=show ? stdout : fopen(BRANCHES_FILE,"w");
    if (!f) { closedir(d); return -1; }
    struct dirent *e;
    int n=0;
    while ((e=readdir(d))) {
        if (!nameOK(e->d_name,MAX_BRANCH_NAME_LEN)) continue;
        fprintf(f,"%s%s\n",same(active,e->d_name)?"*":"",e->d_name);
        n++;
    }
    closedir(d);
    if (!show) TRY(finish(f));
    return n;
}
int loadBranch(const char *name,Branch *b) {
    char p[PATH_MAX];
    CHECK(nameOK(name,MAX_BRANCH_NAME_LEN));
    TRY(join(p,BRANCHES_DIR,name));
    CHECK(readFileContent(p,b->head_commit,HASH_LEN)==8 && idOK(b->head_commit));
    strcpy(b->name,name);
    return 0;
}
int updateBranchHead(const char *name,const char *id) {
    char p[PATH_MAX];
    CHECK(nameOK(name,MAX_BRANCH_NAME_LEN) && idOK(id));
    TRY(join(p,BRANCHES_DIR,name));
    bool fresh=absent(p);
    if (fresh) {
        int n=branchIndex(false);
        CHECK(n>=0 && n<MAX_BRANCHES);
    }
    TRY(writeFileContent(p,id,8));
    if (fresh) TRY(branchIndex(false));
    return 0;
}
int saveBranch(const Branch *b) { return updateBranchHead(b->name,b->head_commit); }
int getHeadCommitHash(char *id) {
    char name[MAX_BRANCH_NAME_LEN];
    Branch b;
    TRY(current(name));
    TRY(loadBranch(name,&b));
    strcpy(id,b.head_commit);
    return 0;
}
int getHeadCommit(Commit *c) {
    Hash id;
    TRY(getHeadCommitHash(id));
    return loadCommit(id,c);
}
int loadRepository(Repository *r) {
    r->initialized=false;
    TRY(current(r->current_branch));
    TRY(loadStagingArea(&r->staging));
    r->initialized=true;
    return 0;
}
int saveRepository(const Repository *r) {
    Branch b;
    TRY(loadBranch(r->current_branch,&b));
    TRY(saveStagingArea(&r->staging));
    return writeFileContent(HEAD_FILE,b.name,strlen(b.name));
}
int gitletInit(void) {
    if (!absent(GITLET_DIR)) { puts("仓库已存在。"); return -1; }
    const char *dirs[]={GITLET_DIR,COMMITS_DIR,BLOBS_DIR,BRANCHES_DIR,STAGING_DIR,REMOTES_DIR};
    for (size_t i=0;i<sizeof dirs/sizeof *dirs;i++) TRY(createDirectory(dirs[i]));
    memset(&head,0,sizeof head);
    strcpy(head.hash,ROOT);
    strcpy(head.parent_hash,ROOT);
    strcpy(head.merge_parent_hash,ROOT);
    strcpy(head.message,"initial commit");
    TRY(saveCommit(&head));
    TRY(updateBranchHead("master",ROOT));
    stage.added_count=stage.removed_count=0;
    TRY(saveStagingArea(&stage));
    TRY(writeFileContent(REMOTES_FILE,"",0));
    TRY(writeFileContent(HEAD_FILE,"master",6));
    puts("Gitlet仓库初始化成功！");
    return 0;
}

static int indexOf(Path names[],int n,const char *name) {
    for (int i=0;i<n;i++) if (same(names[i],name)) return i;
    return -1;
}
static const char *lookup(Commit *c,const char *name) {
    int i=indexOf(c->files,c->file_count,name);
    return i<0 ? "" : c->file_hashes[i];
}
// 使用末项填补空位，文件名与哈希数组必须同步移动。
static void drop(Path paths[],Hash hashes[],int *n,int i) {
    if (i<0 || i==--(*n)) return;
    strcpy(paths[i],paths[*n]);
    if (hashes) strcpy(hashes[i],hashes[*n]);
}
static int put(Path paths[],Hash hashes[],int *n,const char *name,const char *id) {
    int i=indexOf(paths,*n,name);
    if (i<0) {
        CHECK(*n<MAX_FILES);
        i=(*n)++;
        strcpy(paths[i],name);
    }
    strcpy(hashes[i],id);
    return 0;
}
static int state(void) {
    TRY(getHeadCommit(&head));
    return loadStagingArea(&stage);
}
static int added(const char *s) { return indexOf(stage.added_files,stage.added_count,s); }
static int removed(const char *s) { return indexOf(stage.removed_files,stage.removed_count,s); }
int gitletAdd(const char *p) {
    CHECK(nameOK(p,MAX_PATH_LEN));
    TRY(state());
    Blob b;
    if (blobFrom(p,&b)) { puts("请检查文件是否存在、可读且不超过 8192 字节。"); return -1; }
    TRY(saveBlob(&b));
    drop(stage.removed_files,NULL,&stage.removed_count,removed(p));
    if (same(lookup(&head,p),b.hash))
        drop(stage.added_files,stage.added_hashes,&stage.added_count,added(p));
    else TRY(put(stage.added_files,stage.added_hashes,&stage.added_count,p,b.hash));
    TRY(saveStagingArea(&stage));
    printf("已更新暂存区: %s\n",p);
    return 0;
}
static bool matches(const char *p,const char *id) {
    Blob b,old;
    return !blobFrom(p,&b) && !loadBlob(id,&old) && b.size==old.size
        && !memcmp(b.content,old.content,b.size);
}
int gitletRm(const char *p) {
    TRY(state());
    int i=added(p);
    const char *id=lookup(&head,p);
    CHECK(i>=0 || *id);
    if (*id && removed(p)<0) {
        CHECK(stage.removed_count<MAX_FILES);
        if (!absent(p)) {
            CHECK(matches(p,id) || (i>=0 && matches(p,stage.added_hashes[i])));
            TRY(deleteFile(p));
        }
        strcpy(stage.removed_files[stage.removed_count++],p);
    }
    drop(stage.added_files,stage.added_hashes,&stage.added_count,i);
    return saveStagingArea(&stage);
}

// 提交标识涵盖两个父节点、时间、消息和完整文件清单。
static int record(Commit *c,const char *message,const char *second) {
    char branch[MAX_BRANCH_NAME_LEN],*buf=NULL;
    size_t n=0;
    TRY(current(branch));
    CHECK(valid(message,MAX_MESSAGE_LEN));
    strcpy(c->parent_hash,head.hash);
    strcpy(c->merge_parent_hash,second);
    strcpy(c->message,message);
    c->timestamp=time(NULL);
    FILE *f=open_memstream(&buf,&n);
    CHECK(f);
    snapshot(f,c);
    int rc=finish(f);
    if (!rc) digest(buf,n,c->hash);
    free(buf);
    TRY(rc);
    TRY(saveCommit(c));
    TRY(updateBranchHead(branch,c->hash));
    stage.added_count=stage.removed_count=0;
    TRY(saveStagingArea(&stage));
    printf("提交成功！提交ID: %s\n",c->hash);
    return 0;
}
int gitletCommit(const char *message) {
    TRY(state());
    if (!stage.added_count && !stage.removed_count) { puts("暂存区为空。"); return -1; }
    target=head;
    for (int i=0;i<stage.removed_count;i++)
        drop(target.files,target.file_hashes,&target.file_count,
             indexOf(target.files,target.file_count,stage.removed_files[i]));
    for (int i=0;i<stage.added_count;i++) {
        Blob b;
        TRY(loadBlob(stage.added_hashes[i],&b));
        TRY(put(target.files,target.file_hashes,&target.file_count,
                stage.added_files[i],stage.added_hashes[i]));
    }
    return record(&target,message,ROOT);
}

static void printCommit(Commit *c) {
    printf("===\ncommit %s\n",c->hash);
    if (!same(c->merge_parent_hash,ROOT)) printf("Merge: %s %s\n",c->parent_hash,c->merge_parent_hash);
    char date[64]="?";
    struct tm *t=localtime(&c->timestamp);
    if (t) strftime(date,sizeof date,"%Y-%m-%d %H:%M:%S %z",t);
    printf("Date: %s\n%s\n\n",date,c->message);
}
int gitletLog(void) {
    TRY(getHeadCommit(&head));
    for (;;) {
        printCommit(&head);
        if (same(head.hash,ROOT)) return 0;
        Hash id;
        strcpy(id,head.parent_hash);
        TRY(loadCommit(id,&head));
    }
}
static int scan(const char *message) {
    DIR *d=opendir(COMMITS_DIR);
    CHECK(d);
    struct dirent *e;
    bool found=false;
    while ((e=readdir(d))) {
        if (!idOK(e->d_name) || loadCommit(e->d_name,&head)) continue;
        if (!message) printCommit(&head);
        else if (same(message,head.message)) { puts(head.hash); found=true; }
    }
    closedir(d);
    return message && !found ? -1 : 0;
}
int gitletGlobalLog(void) { return scan(NULL); }
int gitletFind(const char *message) { return scan(message); }
int gitletStatus(void) {
    TRY(state());
    puts("=== Branches ===");
    TRY(branchIndex(true));
    puts("\n=== Staged Files ===");
    for (int i=0;i<stage.added_count;i++) puts(stage.added_files[i]);
    puts("\n=== Removed Files ===");
    for (int i=0;i<stage.removed_count;i++) puts(stage.removed_files[i]);
    puts("\n=== Modifications Not Staged For Commit ===");
    for (int i=0;i<head.file_count+stage.added_count;i++) {
        int j=i-head.file_count;
        const char *p=j<0 ? head.files[i] : stage.added_files[j];
        if (j<0 && (added(p)>=0 || removed(p)>=0)) continue;
        if (!matches(p,j<0 ? head.file_hashes[i] : stage.added_hashes[j]))
            printf("%s (%s)\n",p,absent(p)?"deleted":"modified");
    }
    puts("\n=== Untracked Files ===");
    int n=getWorkingFiles(work,MAX_FILES);
    TRY(n);
    for (int i=0;i<n;i++)
        if (added(work[i])<0 && (!*lookup(&head,work[i]) || removed(work[i])>=0)) puts(work[i]);
    return 0;
}
bool hasUncommittedChanges(void) {
    if (state() || stage.added_count || stage.removed_count) return true;
    for (int i=0;i<head.file_count;i++) if (!matches(head.files[i],head.file_hashes[i])) return true;
    return false;
}
int gitletBranch(const char *name) {
    Branch b;
    Hash id;
    CHECK(loadBranch(name,&b)<0 && !strchr(name,'@'));
    TRY(getHeadCommitHash(id));
    return updateBranchHead(name,id);
}
int gitletRmBranch(const char *name) {
    char active[MAX_BRANCH_NAME_LEN],p[PATH_MAX];
    TRY(current(active));
    CHECK(nameOK(name,MAX_BRANCH_NAME_LEN) && !same(active,name));
    TRY(join(p,BRANCHES_DIR,name));
    TRY(deleteFile(p));
    TRY(branchIndex(false));
    return 0;
}
static int restore(const char *p,const char *id) {
    Blob b;
    TRY(loadBlob(id,&b));
    return writeFileContent(p,b.content,b.size);
}
int gitletCheckoutFile(const char *id,const char *p) {
    if (id) TRY(loadCommit(id,&target));
    else TRY(getHeadCommit(&target));
    return restore(p,lookup(&target,p));
}
// 切换前检查全部目标对象，防止覆盖未跟踪文件。
static int apply(Commit *next) {
    Blob b;
    for (int i=0;i<next->file_count;i++) {
        const char *p=next->files[i];
        if (!*lookup(&head,p) && !absent(p)) {
            fprintf(stderr,"未跟踪文件阻止切换: %s\n",p);
            return -1;
        }
        TRY(loadBlob(next->file_hashes[i],&b));
    }
    for (int i=0;i<next->file_count;i++)
        if (!same(lookup(&head,next->files[i]),next->file_hashes[i]))
            TRY(restore(next->files[i],next->file_hashes[i]));
    for (int i=0;i<head.file_count;i++) if (!*lookup(next,head.files[i])) TRY(deleteFile(head.files[i]));
    return 0;
}
int gitletCheckout(const char *name) {
    Branch b;
    CHECK(!strchr(name,'@') && !hasUncommittedChanges());
    TRY(loadBranch(name,&b));
    TRY(loadCommit(b.head_commit,&target));
    TRY(apply(&target));
    return writeFileContent(HEAD_FILE,name,strlen(name));
}
int gitletReset(const char *id) {
    char active[MAX_BRANCH_NAME_LEN];
    CHECK(!hasUncommittedChanges());
    TRY(current(active));
    TRY(loadCommit(id,&target));
    TRY(apply(&target));
    return updateBranchHead(active,id);
}

// 沿两个父指针广度优先遍历。动态数组同时充当队列和已访问集合。
typedef struct { Hash *ids; size_t size,cap; } History;
static bool contains(const History *q,const char *id) {
    for (size_t i=0;i<q->size;i++) if (same(q->ids[i],id)) return true;
    return false;
}
static int enqueue(History *q,const char *id) {
    CHECK(idOK(id));
    if (contains(q,id)) return 0;
    if (q->size==q->cap) {
        size_t n=q->cap ? q->cap*2 : 16;
        Hash *p=realloc(q->ids,n*sizeof(Hash));
        CHECK(p);
        q->ids=p;
        q->cap=n;
    }
    strcpy(q->ids[q->size++],id);
    return 0;
}
static Commit node;
static int history(History *q,const char *id) {
    TRY(enqueue(q,id));
    for (size_t i=0;i<q->size;i++) {
        TRY(loadCommit(q->ids[i],&node));
        if (same(node.hash,ROOT)) continue;
        TRY(enqueue(q,node.parent_hash));
        if (!same(node.merge_parent_hash,ROOT)) TRY(enqueue(q,node.merge_parent_hash));
    }
    return 0;
}
bool isAncestor(const char *a,const char *b) {
    History h={0};
    bool result=!history(&h,b) && contains(&h,a);
    free(h.ids);
    return result;
}
int findCommonAncestor(const char *a,const char *b,char *out) {
    History x={0},y={0};
    int rc=-1;
    if (!history(&x,a) && !history(&y,b)) {
        for (size_t i=0;i<x.size;i++) {
            if (contains(&y,x.ids[i])) {
                strcpy(out,x.ids[i]);
                rc=0;
                break;
            }
        }
    }
    free(x.ids);
    free(y.ids);
    return rc;
}

static Commit merged;
static int conflict(const char *a,const char *b,Hash id) {
    Blob left={0},right={0},result;
    if (*a) TRY(loadBlob(a,&left));
    if (*b) TRY(loadBlob(b,&right));
    CHECK(!memchr(left.content,0,left.size) && !memchr(right.content,0,right.size));
    int n=snprintf(result.content,sizeof result.content,
                   "<<<<<<< HEAD\n%.*s%s=======\n%.*s%s>>>>>>>\n",
                   (int)left.size,left.content,left.size && left.content[left.size-1]!='\n'?"\n":"",
                   (int)right.size,right.content,right.size && right.content[right.size-1]!='\n'?"\n":"");
    CHECK(n>=0 && (size_t)n<sizeof result.content);
    result.size=n;
    digest(result.content,result.size,result.hash);
    TRY(saveBlob(&result));
    strcpy(id,result.hash);
    return 0;
}
int gitletMerge(const char *name) {
    char active[MAX_BRANCH_NAME_LEN],msg[MAX_MESSAGE_LEN];
    Branch b;
    Hash common;
    TRY(current(active));
    CHECK(!same(active,name) && !hasUncommittedChanges());
    TRY(loadBranch(name,&b));
    TRY(loadCommit(b.head_commit,&target));
    if (isAncestor(target.hash,head.hash)) { puts("已是最新版本。"); return 0; }
    if (isAncestor(head.hash,target.hash)) return gitletReset(target.hash);
    TRY(findCommonAncestor(head.hash,target.hash,common));
    TRY(loadCommit(common,&base));
    merged.file_count=0;
    // 两个快照的文件并集。空哈希表示该版本没有此文件。
    for (int i=0;i<head.file_count+target.file_count;i++) {
        int j=i-head.file_count;
        const char *p=j<0 ? head.files[i] : target.files[j];
        const char *a=lookup(&head,p),*other=lookup(&target,p),*old=lookup(&base,p);
        if (j>=0 && *a) continue;
        const char *pick=a;
        Hash result;
        if (same(a,old)) pick=other;
        else if (!same(a,other) && !same(other,old)) {
            TRY(conflict(a,other,result));
            printf("合并冲突: %s，请编辑冲突标记后再次提交。\n",p);
            pick=result;
        }
        if (*pick) TRY(put(merged.files,merged.file_hashes,&merged.file_count,p,pick));
    }
    TRY(apply(&merged));
    snprintf(msg,sizeof msg,"Merged %s into %s.",name,active);
    return record(&merged,msg,target.hash);
}

// 远程地址是本机另一个仓库的 .gitlet 绝对目录。
static bool remoteName(const char *s) {
    return nameOK(s,MAX_REMOTE_NAME_LEN) && !strpbrk(s,"@ \t");
}
int loadRemotes(Remote *r) {
    FILE *f=fopen(REMOTES_FILE,"r");
    CHECK(f);
    int n=0;
    char buf[400];
    while (fgets(buf,sizeof buf,f)) {
        buf[strcspn(buf,"\n")]=0;
        char *sep=strchr(buf,' ');
        if (!sep || n==MAX_REMOTES) { n=-1; break; }
        *sep=0;
        if (!remoteName(buf) || !valid(sep+1,MAX_PATH_LEN)) { n=-1; break; }
        strcpy(r[n].name,buf);
        strcpy(r[n++].path,sep+1);
    }
    if (ferror(f)) n=-1;
    fclose(f);
    return n;
}
int saveRemotes(const Remote *r,int n) {
    char buf[400*MAX_REMOTES]={0};
    CHECK(n>=0 && n<=MAX_REMOTES);
    for (int i=0;i<n;i++) {
        CHECK(remoteName(r[i].name) && valid(r[i].path,MAX_PATH_LEN));
        sprintf(buf+strlen(buf),"%s %s\n",r[i].name,r[i].path);
    }
    return writeFileContent(REMOTES_FILE,buf,strlen(buf));
}
int loadRemote(const char *name,Remote *out) {
    Remote r[MAX_REMOTES];
    int n=loadRemotes(r);
    for (int i=0;i<n;i++) if (same(r[i].name,name)) { *out=r[i]; return 0; }
    return -1;
}
int getRemotePath(const char *name,char *out) {
    Remote r;
    TRY(loadRemote(name,&r));
    strcpy(out,r.path);
    return 0;
}
int gitletAddRemote(const char *name,const char *path) {
    Remote r[MAX_REMOTES],existing;
    char dir[PATH_MAX],here[PATH_MAX],p[PATH_MAX];
    int n=loadRemotes(r);
    CHECK(n>=0 && n<MAX_REMOTES && remoteName(name) && loadRemote(name,&existing)<0);
    CHECK(realpath(path,dir) && realpath(GITLET_DIR,here));
    if (!strrchr(dir,'/') || !same(strrchr(dir,'/'),"/.gitlet")) {
        TRY(join(p,dir,GITLET_DIR));
        CHECK(realpath(p,dir));
    }
    CHECK(!same(dir,here) && valid(dir,MAX_PATH_LEN));
    TRY(join(p,dir,"HEAD"));
    CHECK(fileExists(p));
    strcpy(r[n].name,name);
    strcpy(r[n].path,dir);
    return saveRemotes(r,n+1);
}
int gitletRmRemote(const char *name) {
    Remote r[MAX_REMOTES];
    int n=loadRemotes(r);
    for (int i=0;i<n;i++) if (same(name,r[i].name)) {
        r[i]=r[n-1];
        return saveRemotes(r,n-1);
    }
    return -1;
}
// 只复制可达对象。目标已有同名对象时先逐字节核对。
static int transfer(const char *dir,const char *kind,const char *id) {
    char src[PATH_MAX],dst[PATH_MAX],sub[PATH_MAX];
    CHECK(idOK(id));
    TRY(join(sub,dir,kind));
    TRY(join(dst,sub,id));
    TRY(join(sub,GITLET_DIR,kind));
    TRY(join(src,sub,id));
    if (absent(dst)) return copyFile(src,dst);
    CHECK(fileExists(src) && fileExists(dst));
    FILE *a=fopen(src,"rb");
    CHECK(a);
    FILE *b=fopen(dst,"rb");
    if (!b) { fclose(a); return -1; }
    int x,y;
    do { x=fgetc(a); y=fgetc(b); } while (x==y && x!=EOF);
    bool ok=x==y && !ferror(a) && !ferror(b);
    fclose(a);
    fclose(b);
    return ok ? 0 : -1;
}
int copyBlob(const char *id,const char *dir) { return transfer(dir,"blobs",id); }
int copyCommitAndAncestors(const char *id,const char *dir) {
    History h={0};
    int rc=history(&h,id);
    for (size_t i=h.size;!rc && i>0;i--) {
        rc=loadCommit(h.ids[i-1],&node);
        for (int j=0;!rc && j<node.file_count;j++) rc=copyBlob(node.file_hashes[j],dir);
        if (!rc) rc=transfer(dir,"commits",node.hash);
    }
    free(h.ids);
    return rc;
}
static int enterRemote(const char *name,char *home) {
    Path dir;
    TRY(getRemotePath(name,dir));
    CHECK(getcwd(home,PATH_MAX));
    char *end=strrchr(dir,'/');
    CHECK(end && same(end,"/.gitlet"));
    *end=0;
    return chdir(dir);
}
static int tracking(const char *remote,const char *branch,char *out) {
    CHECK(remoteName(remote) && nameOK(branch,MAX_BRANCH_NAME_LEN) && !strchr(branch,'@'));
    CHECK(snprintf(out,MAX_BRANCH_NAME_LEN,"%s@%s",remote,branch)<MAX_BRANCH_NAME_LEN);
    return 0;
}
int gitletFetch(const char *name,const char *branch) {
    char home[PATH_MAX],dir[PATH_MAX],ref[MAX_BRANCH_NAME_LEN];
    Branch b;
    TRY(tracking(name,branch,ref));
    CHECK(realpath(GITLET_DIR,dir));
    TRY(enterRemote(name,home));
    int rc=loadBranch(branch,&b);
    if (!rc) rc=copyCommitAndAncestors(b.head_commit,dir);
    TRY(chdir(home));
    TRY(rc);
    return updateBranchHead(ref,b.head_commit);
}
int gitletPull(const char *name,const char *branch) {
    char ref[MAX_BRANCH_NAME_LEN];
    TRY(tracking(name,branch,ref));
    TRY(gitletFetch(name,branch));
    return gitletMerge(ref);
}
static int acceptPush(const char *branch,const char *id) {
    Branch b;
    char active[MAX_BRANCH_NAME_LEN];
    TRY(current(active));
    if (!loadBranch(branch,&b) && !isAncestor(b.head_commit,id)) {
        puts("远端已有新提交，请先 pull。");
        return -1;
    }
    if (same(active,branch)) return gitletReset(id);
    return updateBranchHead(branch,id);
}
int gitletPush(const char *name,const char *branch) {
    char home[PATH_MAX],ref[MAX_BRANCH_NAME_LEN];
    Path dir;
    Hash id;
    TRY(tracking(name,branch,ref));
    TRY(getRemotePath(name,dir));
    TRY(getHeadCommitHash(id));
    TRY(loadCommit(id,&target));
    // 在写入任何对象前，先确认远端分支可以快进且工作区干净。
    TRY(enterRemote(name,home));
    Branch old;
    char active[MAX_BRANCH_NAME_LEN],path[PATH_MAX];
    int ok=!current(active) && !join(path,BRANCHES_DIR,branch);
    bool exists=ok && !absent(path);
    if (exists && loadBranch(branch,&old)) ok=0;
    if (ok && same(active,branch)) {
        if (hasUncommittedChanges()) ok=0;
        for (int i=0;ok && i<target.file_count;i++) {
            const char *p=target.files[i];
            if (!*lookup(&head,p) && !absent(p)) ok=0;
        }
    }
    TRY(chdir(home));
    CHECK(ok);
    if (exists && !isAncestor(old.head_commit,id)) {
        puts("远端已有新提交，请先 pull。");
        return -1;
    }
    TRY(copyCommitAndAncestors(id,dir));
    TRY(enterRemote(name,home));
    int rc=acceptPush(branch,id);
    TRY(chdir(home));
    return rc;
}
