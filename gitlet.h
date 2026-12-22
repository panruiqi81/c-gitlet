#ifndef GITLET_H
#define GITLET_H
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <time.h>
#include <sys/stat.h>
#include <dirent.h>

#define MAX_PATH_LEN 256
#define MAX_MESSAGE_LEN 512
#define MAX_BRANCH_NAME_LEN 64
#define MAX_REMOTE_NAME_LEN 64
#define HASH_LEN 40
#define MAX_FILES 1000
#define MAX_BRANCHES 100
#define MAX_REMOTES 10
#define GITLET_DIR ".gitlet"
#define COMMITS_DIR ".gitlet/commits"
#define BLOBS_DIR ".gitlet/blobs"
#define BRANCHES_DIR ".gitlet/branches"
#define STAGING_DIR ".gitlet/staging"
#define REMOTES_DIR ".gitlet/remotes"
#define HEAD_FILE ".gitlet/HEAD"
#define BRANCHES_FILE ".gitlet/branches.txt"
#define REMOTES_FILE ".gitlet/remotes.txt"

typedef char Path[MAX_PATH_LEN];
typedef char Hash[HASH_LEN+1];
typedef struct Blob {
    Hash hash;
    char content[8192];
    size_t size;
} Blob;
typedef struct Commit {
    Hash hash, parent_hash, merge_parent_hash;
    char message[MAX_MESSAGE_LEN];
    time_t timestamp;
    Path files[MAX_FILES];
    Hash file_hashes[MAX_FILES];
    int file_count;
} Commit;
typedef struct Branch {
    char name[MAX_BRANCH_NAME_LEN];
    Hash head_commit;
} Branch;
typedef struct StagingArea {
    Path added_files[MAX_FILES];
    Hash added_hashes[MAX_FILES];
    Path removed_files[MAX_FILES];
    int added_count, removed_count;
} StagingArea;
typedef struct Remote {
    char name[MAX_REMOTE_NAME_LEN];
    Path path;
} Remote;
typedef struct Repository {
    char current_branch[MAX_BRANCH_NAME_LEN];
    StagingArea staging;
    bool initialized;
} Repository;

void computeHash(const char*,char*);
int readFileContent(const char*,char*,size_t);
int writeFileContent(const char*,const char*,size_t);
bool fileExists(const char*);
int copyFile(const char*,const char*);
int deleteFile(const char*);
int createDirectory(const char*);
int getWorkingFiles(Path[],int);
int copyDirectory(const char*,const char*);
void normalizePath(char*);
int gitletInit(void);
int gitletAdd(const char*);
int gitletRm(const char*);
int gitletCommit(const char*);
int gitletLog(void);
int gitletGlobalLog(void);
int gitletFind(const char*);
int gitletStatus(void);
int gitletCheckout(const char*);
int gitletCheckoutFile(const char*,const char*);
int gitletBranch(const char*);
int gitletRmBranch(const char*);
int gitletReset(const char*);
int gitletMerge(const char*);
int gitletAddRemote(const char*,const char*);
int gitletRmRemote(const char*);
int gitletPush(const char*,const char*);
int gitletFetch(const char*,const char*);
int gitletPull(const char*,const char*);

int loadRepository(Repository*);
int saveRepository(const Repository*);
int loadCommit(const char*,Commit*);
int saveCommit(const Commit*);
int getHeadCommit(Commit*);
int getHeadCommitHash(char*);
int updateBranchHead(const char*,const char*);
int loadBranch(const char*,Branch*);
int saveBranch(const Branch*);
int loadStagingArea(StagingArea*);
int saveStagingArea(const StagingArea*);
int loadBlob(const char*,Blob*);
int saveBlob(const Blob*);
int findCommonAncestor(const char*,const char*,char*);
bool hasUncommittedChanges(void);
bool isAncestor(const char*,const char*);
int getRemotePath(const char*,char*);
int loadRemotes(Remote*);
int saveRemotes(const Remote*,int);
int loadRemote(const char*,Remote*);
int copyCommitAndAncestors(const char*,const char*);
int copyBlob(const char*,const char*);
#endif
