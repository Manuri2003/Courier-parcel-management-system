#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define Q_CAP  100
#define RV_CAP 100           /* max receiver records captured on dispatch  */
#define CR_CAP 100           /* max confirmed receiver records (Menu 6)    */
#define ID_LEN  20
#define NM_LEN  50
#define DT_LEN  12
#define ST_LEN  20

#ifdef _WIN32
  #define CLS()  system("cls")
#else
  #define CLS()  system("clear")
#endif

#define PAUSE() do { \
    printf("\nPress Enter to continue..."); \
    int _c; while((_c=getchar())!='\n'&&_c!=EOF); getchar(); \
} while(0)

typedef struct Parcel {
    char id      [ID_LEN];
    char sender  [NM_LEN];
    char receiver[NM_LEN];
    char date    [DT_LEN];
    char status  [ST_LEN];   /* Pending | Assigned | Dispatched */
    struct Parcel *next;
    struct Parcel *prev;
} Parcel;

typedef struct {
    Parcel *head;
    Parcel *tail;
    int     count;
} ParcelList;

/* DS 1: QUEUE -- circular array of parcel IDs */
typedef struct {
    char arr[Q_CAP][ID_LEN];
    int  front, rear, size;
} Queue;

/* DS 2: DOUBLY CIRCULAR LINKED LIST -- Driver node */
typedef struct Driver {
    char id  [ID_LEN];
    char name[NM_LEN];
    struct Driver *next;
    struct Driver *prev;
} Driver;

typedef struct {
    Driver *head;
    Driver *rr;              /* round-robin pointer */
    int     count;
} DriverRing;

typedef struct AssignNode {
    char parcelId  [ID_LEN];
    char driverId  [ID_LEN];
    char driverName[NM_LEN];
    char sender    [NM_LEN];
    char receiver  [NM_LEN];
    char date      [DT_LEN];
    struct AssignNode *next;
    struct AssignNode *prev;
} AssignNode;

typedef struct {
    AssignNode *head;
    AssignNode *tail;
    int         count;
} AssignList;

/* DS 4a: STACK -- Undo log */
typedef enum {
    OP_ADD_P, OP_DEL_P, OP_UPD_P,
    OP_ASSIGN, OP_UNASSIGN, OP_DISPATCH,
    OP_ADD_D, OP_DEL_D,
    OP_URGENT    /* Fix 3: mark-urgent is now undoable */
} OpType;

typedef struct {
    char id[ID_LEN], sender[NM_LEN], receiver[NM_LEN];
    char date[DT_LEN], status[ST_LEN];
} PSnap;

typedef struct {
    char parcelId[ID_LEN], driverId[ID_LEN], driverName[NM_LEN];
    char sender[NM_LEN], receiver[NM_LEN], date[DT_LEN];
} ASnap;

typedef struct UndoNode {
    OpType          type;
    PSnap           p;
    PSnap           oldP;
    char            dId[ID_LEN], dName[NM_LEN];
    ASnap           a;
    int             urgentOldPos;
    struct UndoNode *next;
} UndoNode;

typedef struct { UndoNode *top; int size; } UndoStack;


typedef struct DelivNode {
    char id[ID_LEN], sender[NM_LEN], receiver[NM_LEN], date[DT_LEN];
    struct DelivNode *next;
} DelivNode;

typedef struct { DelivNode *top; int size; } DelivStack;


typedef struct {
    char parcelId  [ID_LEN];
    char receiverName[NM_LEN];
    char senderName  [NM_LEN];
    char driverName  [NM_LEN];
    char date        [DT_LEN];
} ReceiverRecord;

ReceiverRecord RV[RV_CAP];   /* receiver dispatch log array */
int            RV_n = 0;     /* number of entries recorded  */


typedef struct {
    char parcelId     [ID_LEN];
    char receiverName [NM_LEN];
    char senderName   [NM_LEN];
    char confirmedDate[DT_LEN];
} ConfirmedReceiver;

ConfirmedReceiver CR[CR_CAP];  /* confirmed delivery log array */
int               CR_n = 0;   /* number of confirmations recorded */
ParcelList PL = {NULL, NULL, 0};
Queue      PQ = {{{0}}, 0, -1, 0};
DriverRing DR = {NULL, NULL, 0};
UndoStack  US = {NULL, 0};
DelivStack DS = {NULL, 0};
AssignList AL = {NULL, NULL, 0};

AssignNode *addAssignment(const char *pid, const char *did,
                          const char *dname, const char *sender,
                          const char *receiver, const char *date)
{
    AssignNode *a = (AssignNode*)calloc(1, sizeof(AssignNode));
    if (!a) { printf("Memory error.\n"); return NULL; }
    strncpy(a->parcelId,   pid,      ID_LEN-1);
    strncpy(a->driverId,   did,      ID_LEN-1);
    strncpy(a->driverName, dname,    NM_LEN-1);
    strncpy(a->sender,     sender,   NM_LEN-1);
    strncpy(a->receiver,   receiver, NM_LEN-1);
    strncpy(a->date,       date,     DT_LEN-1);
    a->next = a->prev = NULL;
    if (!AL.tail) {
        AL.head = AL.tail = a;
    } else {
        a->prev       = AL.tail;
        AL.tail->next = a;
        AL.tail       = a;
    }
    AL.count++;
    return a;
}

AssignNode *findAssignment(const char *pid) {
    AssignNode *t = AL.head;
    while (t) {
        if (strcmp(t->parcelId, pid) == 0) return t;
        t = t->next;
    }
    return NULL;
}

void removeAssignment(AssignNode *a) {
    if (!a) return;
    if (a->prev) a->prev->next = a->next; else AL.head = a->next;
    if (a->next) a->next->prev = a->prev; else AL.tail = a->prev;
    AL.count--;
    free(a);
}

void removeAssignmentById(const char *pid) {
    removeAssignment(findAssignment(pid));
}

int validateDate(char *d) {
    int y, m, dd;
    if (sscanf(d, "%d-%d-%d", &y, &m, &dd) != 3) return 0;
    if (y < 1900 || y > 2100 || m < 1 || m > 12 || dd < 1) return 0;
    int days[] = {31,28,31,30,31,30,31,31,30,31,30,31};
    if ((y%4==0 && y%100!=0)||(y%400==0)) days[1] = 29;
    return dd <= days[m-1];
}

void enqueue(char *id) {
    if (PQ.size == Q_CAP) { printf("Queue full.\n"); return; }
    PQ.rear = (PQ.rear + 1) % Q_CAP;
    strncpy(PQ.arr[PQ.rear], id, ID_LEN-1);
    PQ.size++;
}

void enqueueFront(char *id) {
    if (PQ.size == Q_CAP) { printf("Queue full.\n"); return; }
    PQ.front = (PQ.front - 1 + Q_CAP) % Q_CAP;
    strncpy(PQ.arr[PQ.front], id, ID_LEN-1);
    PQ.size++;
}

int dequeue(char *out) {
    if (PQ.size == 0) return 0;
    strncpy(out, PQ.arr[PQ.front], ID_LEN-1);
    PQ.front = (PQ.front + 1) % Q_CAP;
    PQ.size--;
    return 1;
}

void qRemove(char *id) {
    for (int i = 0; i < PQ.size; i++) {
        int idx = (PQ.front + i) % Q_CAP;
        if (strcmp(PQ.arr[idx], id) == 0) {
            for (int j = i; j < PQ.size - 1; j++) {
                int cur = (PQ.front + j)     % Q_CAP;
                int nxt = (PQ.front + j + 1) % Q_CAP;
                strncpy(PQ.arr[cur], PQ.arr[nxt], ID_LEN-1);
            }
            PQ.rear = (PQ.rear - 1 + Q_CAP) % Q_CAP;
            PQ.size--;
            return;
        }
    }
}

void qInsertAt(char *id, int pos) {
    if (PQ.size == Q_CAP) { printf("Queue full.\n"); return; }
    if (pos < 0)        pos = 0;
    if (pos > PQ.size)  pos = PQ.size;

    PQ.rear = (PQ.rear + 1) % Q_CAP;
    PQ.size++;

    for (int i = PQ.size - 1; i > pos; i--) {
        int dst = (PQ.front + i)     % Q_CAP;
        int src = (PQ.front + i - 1) % Q_CAP;
        strncpy(PQ.arr[dst], PQ.arr[src], ID_LEN-1);
    }

    strncpy(PQ.arr[(PQ.front + pos) % Q_CAP], id, ID_LEN-1);
}

void addParcel(char *id, char *sender, char *receiver, char *date) {
    Parcel *t = PL.head;
    while (t) {
        if (strcmp(t->id, id) == 0) {
            printf("Parcel ID '%s' already exists.\n", id); return;
        }
        t = t->next;
    }
    Parcel *p = (Parcel*)malloc(sizeof(Parcel));
    if (!p) { printf("Memory error.\n"); return; }
    strncpy(p->id,       id,       ID_LEN-1);
    strncpy(p->sender,   sender,   NM_LEN-1);
    strncpy(p->receiver, receiver, NM_LEN-1);
    strncpy(p->date,     date,     DT_LEN-1);
    strcpy (p->status,   "Pending");
    p->next = p->prev = NULL;
    if (!PL.tail) {
        PL.head = PL.tail = p;
    } else {
        p->prev       = PL.tail;
        PL.tail->next = p;
        PL.tail       = p;
    }
    PL.count++;
    enqueue(id);
}

void deleteParcel(char *id) {
    Parcel *p = PL.head;
    while (p && strcmp(p->id, id) != 0) p = p->next;
    if (!p) return;
    if (p->prev) p->prev->next = p->next; else PL.head = p->next;
    if (p->next) p->next->prev = p->prev; else PL.tail = p->prev;
    PL.count--;
    qRemove(id);
    free(p);
}

Parcel *findParcel(char *id) {
    Parcel *t = PL.head;
    while (t) { if (strcmp(t->id, id) == 0) return t; t = t->next; }
    return NULL;
}

void addDriver(char *id, char *name) {
    if (DR.head) {
        Driver *t = DR.head;
        do {
            if (strcmp(t->id, id) == 0) {
                printf("Driver ID '%s' already exists.\n", id); return;
            }
            t = t->next;
        } while (t != DR.head);
    }
    Driver *d = (Driver*)malloc(sizeof(Driver));
    if (!d) { printf("Memory error.\n"); return; }
    strncpy(d->id,   id,   ID_LEN-1);
    strncpy(d->name, name, NM_LEN-1);
    if (!DR.head) {
        d->next = d->prev = d;
        DR.head = DR.rr = d;
    } else {
        Driver *tail  = DR.head->prev;
        tail->next    = d;
        d->prev       = tail;
        d->next       = DR.head;
        DR.head->prev = d;
    }
    DR.count++;
}

void deleteDriver(char *id) {
    if (!DR.head) { printf("No drivers.\n"); return; }
    Driver *d = DR.head;
    do { if (strcmp(d->id, id) == 0) break; d = d->next; } while (d != DR.head);
    if (strcmp(d->id, id) != 0) { printf("Driver '%s' not found.\n", id); return; }
    if (DR.rr == d) DR.rr = (d->next == d) ? NULL : d->next;
    if (d->next == d) {
        free(d); DR.head = DR.rr = NULL; DR.count = 0; return;
    }
    d->prev->next = d->next;
    d->next->prev = d->prev;
    if (d == DR.head) DR.head = d->next;
    DR.count--;
    free(d);
}

void sortParcelsByDate(void) {
    if (!PL.head || !PL.head->next) { printf("Nothing to sort.\n"); return; }
    Parcel *sorted = NULL;
    Parcel *cur = PL.head;
    while (cur) {
        Parcel *nxt = cur->next;
        cur->prev = cur->next = NULL;
        if (!sorted || strcmp(cur->date, sorted->date) <= 0) {
            cur->next = sorted;
            if (sorted) sorted->prev = cur;
            sorted = cur;
        } else {
            Parcel *t = sorted;
            while (t->next && strcmp(cur->date, t->next->date) > 0)
                t = t->next;
            cur->next = t->next;
            cur->prev = t;
            if (t->next) t->next->prev = cur;
            t->next = cur;
        }
        cur = nxt;
    }
    PL.head = sorted;
    PL.tail = sorted;
    while (PL.tail->next) PL.tail = PL.tail->next;
    printf("Parcels sorted by date (oldest first).\n");
}

void sortDriversByName(void) {
    if (!DR.head || DR.count < 2) { printf("Nothing to sort.\n"); return; }
    Driver *oldTail  = DR.head->prev;
    oldTail->next    = NULL;
    DR.head->prev    = NULL;
    Driver *sorted = NULL;
    Driver *cur = DR.head;
    while (cur) {
        Driver *nxt = cur->next;
        cur->prev = cur->next = NULL;
        if (!sorted || strcmp(cur->name, sorted->name) <= 0) {
            cur->next = sorted;
            if (sorted) sorted->prev = cur;
            sorted = cur;
        } else {
            Driver *t = sorted;
            while (t->next && strcmp(cur->name, t->next->name) > 0)
                t = t->next;
            cur->next = t->next;
            cur->prev = t;
            if (t->next) t->next->prev = cur;
            t->next = cur;
        }
        cur = nxt;
    }
    Driver *newTail = sorted;
    while (newTail->next) newTail = newTail->next;
    newTail->next = sorted;
    sorted->prev  = newTail;
    DR.head = sorted;
    DR.rr   = sorted;
    printf("Drivers sorted by name (ascending).\n");
}

void sortAssignmentsByParcelId(void) {
    if (!AL.head || !AL.head->next) { printf("Nothing to sort.\n"); return; }
    AssignNode *sorted = NULL;
    AssignNode *cur = AL.head;
    while (cur) {
        AssignNode *nxt = cur->next;
        cur->prev = cur->next = NULL;
        if (!sorted || strcmp(cur->parcelId, sorted->parcelId) <= 0) {
            cur->next = sorted;
            if (sorted) sorted->prev = cur;
            sorted = cur;
        } else {
            AssignNode *t = sorted;
            while (t->next && strcmp(cur->parcelId, t->next->parcelId) > 0)
                t = t->next;
            cur->next = t->next;
            cur->prev = t;
            if (t->next) t->next->prev = cur;
            t->next = cur;
        }
        cur = nxt;
    }
    AL.head = sorted;
    AL.tail = sorted;
    while (AL.tail->next) AL.tail = AL.tail->next;
    printf("Assignments sorted by parcel ID (ascending).\n");
}

void sortAssignmentsByDriverName(void) {
    if (!AL.head || !AL.head->next) { printf("Nothing to sort.\n"); return; }
    AssignNode *sorted = NULL;
    AssignNode *cur = AL.head;
    while (cur) {
        AssignNode *nxt = cur->next;
        cur->prev = cur->next = NULL;
        if (!sorted || strcmp(cur->driverName, sorted->driverName) <= 0) {
            cur->next = sorted;
            if (sorted) sorted->prev = cur;
            sorted = cur;
        } else {
            AssignNode *t = sorted;
            while (t->next && strcmp(cur->driverName, t->next->driverName) > 0)
                t = t->next;
            cur->next = t->next;
            cur->prev = t;
            if (t->next) t->next->prev = cur;
            t->next = cur;
        }
        cur = nxt;
    }
    AL.head = sorted;
    AL.tail = sorted;
    while (AL.tail->next) AL.tail = AL.tail->next;
    printf("Assignments sorted by driver name (ascending).\n");
}

void undoAction(void) {
    if (!US.top) { printf("Nothing to undo.\n"); return; }
    UndoNode *e = US.top;
    US.top = e->next;
    US.size--;

    switch (e->type) {

        case OP_ADD_P:
            deleteParcel(e->p.id);
            printf("UNDO: Removed parcel '%s'.\n", e->p.id);
            break;

        case OP_DEL_P:
            addParcel(e->p.id, e->p.sender, e->p.receiver, e->p.date);
            { Parcel *rp = findParcel(e->p.id);
              if (rp) strncpy(rp->status, e->p.status, ST_LEN-1); }
            printf("UNDO: Restored parcel '%s'.\n", e->p.id);
            break;

        case OP_UPD_P: {
            Parcel *up = findParcel(e->p.id);
            if (up) {
                strncpy(up->sender,   e->oldP.sender,   NM_LEN-1);
                strncpy(up->receiver, e->oldP.receiver, NM_LEN-1);
                strncpy(up->date,     e->oldP.date,     DT_LEN-1);
            }
            printf("UNDO: Reverted parcel '%s' to previous values.\n", e->p.id);
            break; }

        case OP_ASSIGN:
        case OP_UNASSIGN:
            removeAssignmentById(e->a.parcelId);
            { Parcel *ap = findParcel(e->a.parcelId);
              if (ap) strncpy(ap->status, "Pending", ST_LEN-1); }
            printf("UNDO: Removed assignment of parcel '%s'.\n", e->a.parcelId);
            break;

        case OP_DISPATCH: {
            Parcel *dp = findParcel(e->a.parcelId);
            if (!dp) {
                addParcel(e->a.parcelId, e->a.sender,
                          e->a.receiver, e->a.date);
                dp = findParcel(e->a.parcelId);
            }
            if (dp) {
                strncpy(dp->status, "Assigned", ST_LEN-1);
                int inQ = 0;
                for (int i = 0; i < PQ.size; i++)
                    if (strcmp(PQ.arr[(PQ.front+i)%Q_CAP],
                               e->a.parcelId) == 0) { inQ = 1; break; }
                if (!inQ) enqueueFront(e->a.parcelId);
                if (e->a.driverId[0] != 0 && !findAssignment(e->a.parcelId))
                    addAssignment(e->a.parcelId, e->a.driverId,
                                  e->a.driverName, e->a.sender,
                                  e->a.receiver,   e->a.date);
            }
            printf("UNDO: Parcel '%s' reverted to Assigned.\n", e->a.parcelId);
            break; }

        case OP_ADD_D:
            deleteDriver(e->dId);
            printf("UNDO: Removed driver '%s'.\n", e->dId);
            break;

        case OP_DEL_D:
            addDriver(e->dId, e->dName);
            printf("UNDO: Restored driver '%s'.\n", e->dId);
            break;

        case OP_URGENT: {
            int inQ = 0;
            int curPos = -1;
            for (int i = 0; i < PQ.size; i++) {
                if (strcmp(PQ.arr[(PQ.front+i)%Q_CAP], e->p.id) == 0) {
                    inQ = 1;
                    curPos = i;
                    break;
                }
            }
            if (!inQ) {
                printf("UNDO: Parcel '%s' is no longer in the queue "
                       "(already dispatched). Cannot restore position.\n",
                       e->p.id);
                break;
            }
            if (curPos != 0) {
                printf("UNDO: Parcel '%s' is at position %d, not at front. "
                       "Queue order has changed -- skipping urgent undo.\n",
                       e->p.id, curPos + 1);
                break;
            }
            qRemove(e->p.id);
            qInsertAt(e->p.id, e->urgentOldPos);
            printf("UNDO: Parcel '%s' moved back to position %d in queue.\n",
                   e->p.id, e->urgentOldPos + 1);
            break; }
    }
    free(e);
}

void pushDelivered(char *id, char *s, char *r, char *d) {
    DelivNode *n = (DelivNode*)malloc(sizeof(DelivNode));
    if (!n) { printf("Memory error.\n"); return; }
    strncpy(n->id,       id, ID_LEN-1);
    strncpy(n->sender,   s,  NM_LEN-1);
    strncpy(n->receiver, r,  NM_LEN-1);
    strncpy(n->date,     d,  DT_LEN-1);
    n->next = DS.top;
    DS.top  = n;
    DS.size++;
}

void assignDriver(char *pid, char *did) {
    Parcel *p = findParcel(pid);
    if (!p)                           { printf("Parcel '%s' not found.\n", pid); return; }
    if (strcmp(p->status, "Pending")) { printf("Status is '%s' - must be Pending.\n", p->status); return; }
    if (findAssignment(pid))          { printf("Parcel '%s' is already assigned.\n", pid); return; }
    if (!DR.head)                     { printf("No drivers available.\n"); return; }
    Driver *d = DR.head;
    do { if (strcmp(d->id, did) == 0) break; d = d->next; } while (d != DR.head);
    if (strcmp(d->id, did) != 0)      { printf("Driver '%s' not found.\n", did); return; }
    UndoNode *u = (UndoNode*)calloc(1, sizeof(UndoNode));
    u->type = OP_ASSIGN;
    strncpy(u->a.parcelId,   pid,         ID_LEN-1);
    strncpy(u->a.driverId,   did,         ID_LEN-1);
    strncpy(u->a.driverName, d->name,     NM_LEN-1);
    strncpy(u->a.sender,     p->sender,   NM_LEN-1);
    strncpy(u->a.receiver,   p->receiver, NM_LEN-1);
    strncpy(u->a.date,       p->date,     DT_LEN-1);
    u->next = US.top; US.top = u; US.size++;
    addAssignment(pid, did, d->name, p->sender, p->receiver, p->date);
    strncpy(p->status, "Assigned", ST_LEN-1);
    printf("Parcel '%s' assigned to driver '%s' (%s). (Undoable)\n",
           pid, did, d->name);
}

void autoAssign(void) {
    if (!PL.head) { printf("No parcels.\n");  return; }
    if (!DR.head) { printf("No drivers.\n");  return; }
    if (!DR.rr)   DR.rr = DR.head;
    Parcel *p = PL.head;
    while (p) {
        if (strcmp(p->status, "Pending") == 0 && !findAssignment(p->id)) break;
        p = p->next;
    }
    if (!p) { printf("No unassigned pending parcels.\n"); return; }
    UndoNode *u = (UndoNode*)calloc(1, sizeof(UndoNode));
    u->type = OP_ASSIGN;
    strncpy(u->a.parcelId,   p->id,        ID_LEN-1);
    strncpy(u->a.driverId,   DR.rr->id,    ID_LEN-1);
    strncpy(u->a.driverName, DR.rr->name,  NM_LEN-1);
    strncpy(u->a.sender,     p->sender,    NM_LEN-1);
    strncpy(u->a.receiver,   p->receiver,  NM_LEN-1);
    strncpy(u->a.date,       p->date,      DT_LEN-1);
    u->next = US.top; US.top = u; US.size++;
    addAssignment(p->id, DR.rr->id, DR.rr->name,
                  p->sender, p->receiver, p->date);
    strncpy(p->status, "Assigned", ST_LEN-1);
    printf("Auto-assigned: '%s' -> Driver '%s' (%s). (Undoable)\n",
           p->id, DR.rr->id, DR.rr->name);
    DR.rr = DR.rr->next;
}

void dispatchParcel(void) {
    if (PQ.size == 0) { printf("Queue is empty.\n"); return; }
    char pid[ID_LEN];
    strncpy(pid, PQ.arr[PQ.front], ID_LEN-1);
    Parcel *p = findParcel(pid);
    if (!p) { dequeue(pid); printf("Stale queue entry '%s' removed.\n", pid); return; }
    if (strcmp(p->status, "Assigned") != 0) {
        printf("Parcel '%s' is '%s' -- assign it to a driver first.\n",
               pid, p->status); return;
    }
    UndoNode *u = (UndoNode*)calloc(1, sizeof(UndoNode));
    u->type = OP_DISPATCH;
    strncpy(u->a.parcelId,  pid,         ID_LEN-1);
    strncpy(u->a.sender,    p->sender,   NM_LEN-1);
    strncpy(u->a.receiver,  p->receiver, NM_LEN-1);
    strncpy(u->a.date,      p->date,     DT_LEN-1);
    AssignNode *an = findAssignment(pid);
    if (an) {
        strncpy(u->a.driverId,   an->driverId,   ID_LEN-1);
        strncpy(u->a.driverName, an->driverName, NM_LEN-1);
    }
    u->next = US.top; US.top = u; US.size++;
    dequeue(pid);
    strncpy(p->status, "Dispatched", ST_LEN-1);

    if (RV_n < RV_CAP) {
        strncpy(RV[RV_n].parcelId,    pid,        ID_LEN-1);
        strncpy(RV[RV_n].receiverName, p->receiver, NM_LEN-1);
        strncpy(RV[RV_n].senderName,   p->sender,   NM_LEN-1);
        strncpy(RV[RV_n].driverName,
                an ? an->driverName : "Unknown",   NM_LEN-1);
        strncpy(RV[RV_n].date,         p->date,     DT_LEN-1);
        RV_n++;
    } else {
        printf("Warning: receiver log full -- record not saved.\n");
    }

    removeAssignment(an);
    printf("Parcel '%s' dispatched to '%s'. (Undoable)\n", pid, p->receiver);
}

void confirmDelivery(void) {
    char pid[ID_LEN], rname[NM_LEN];
    printf("Parcel ID     : "); scanf("%19s", pid);
    printf("Receiver Name : "); scanf("%49s", rname);
    Parcel *p = findParcel(pid);
    if (!p) { printf("Parcel '%s' not found.\n", pid); return; }
    if (strcmp(p->status, "Dispatched") != 0) {
        printf("Cannot confirm delivery.\n");
        printf("  Current status : %s\n", p->status);
        printf("  Required status: Dispatched\n");
        printf("  Parcel must be dispatched before delivery is confirmed.\n");
        return;
    }
    if (strcmp(p->receiver, rname) != 0) {
        printf("Receiver name does not match the records.\n");
        return;
    }
    char yn[6];
    printf("Confirm delivery of '%s' to '%s'? (yes/no): ", pid, rname);
    scanf("%5s", yn);
    if (strcmp(yn, "yes") != 0 && strcmp(yn, "Yes") != 0) {
        printf("Delivery not confirmed.\n");
        return;
    }
    pushDelivered(p->id, p->sender, p->receiver, p->date);

    if (CR_n < CR_CAP) {
        strncpy(CR[CR_n].parcelId,      p->id,       ID_LEN-1);
        strncpy(CR[CR_n].receiverName,  p->receiver, NM_LEN-1);
        strncpy(CR[CR_n].senderName,    p->sender,   NM_LEN-1);
        strncpy(CR[CR_n].confirmedDate, p->date,     DT_LEN-1);
        CR_n++;
    } else {
        printf("Warning: confirmed receiver log full -- record not saved.\n");
    }

    deleteParcel(pid);
    printf("Delivery confirmed. Parcel '%s' archived.\n", pid);
}

int main(void) {
    int ch;
    char id[ID_LEN], s[NM_LEN], r[NM_LEN], dt[DT_LEN], did[ID_LEN];

    do {
        CLS();
        printf("+=============================================+\n");
        printf("|        COURIER MANAGEMENT SYSTEM           |\n");
        printf("+=============================================+\n");
        printf("|  1.  Parcel Management                     |\n");
        printf("|  2.  Driver Management                     |\n");
        printf("|  3.  Assignment Management                 |\n");
        printf("|  4.  Parcel Queue Management               |\n");
        printf("|  5.  Dispatch Next Parcel                  |\n");
        printf("|  6.  Delivery Management                   |\n");
        printf("|  7.  Undo Last Action                      |\n");
        printf("|  0.  Exit                                  |\n");
        printf("+=============================================+\n");
        printf("Choice: ");
        if (scanf("%d", &ch) != 1) {
            int c; while((c=getchar())!='\n'&&c!=EOF);
            ch = -1;
        }

        if (ch == 1) {
            int sub;
            do {
                CLS();
                printf("+---------------------------------------------+\n");
                printf("|  PARCEL MANAGEMENT                          |\n");
                printf("+=============================================+\n");
                printf("|  1.  Add Parcel                             |\n");
                printf("|  2.  Search Parcel                          |\n");
                printf("|  3.  Update Parcel                          |\n");
                printf("|  4.  Delete Parcel                          |\n");
                printf("|  5.  Show All  (oldest first)               |\n");
                printf("|  6.  Show All  (newest first)               |\n");
                printf("|  7.  Sort by Date                           |\n");
                printf("|  0.  Back                                   |\n");
                printf("+---------------------------------------------+\n");
                printf("Choice: ");
                if (scanf("%d", &sub) != 1) {
                    int c; while((c=getchar())!='\n'&&c!=EOF); sub = -1;
                }
                CLS();

                if (sub == 1) {
                    printf("Parcel ID        : "); scanf("%19s", id);
                    if (findParcel(id)) {
                        printf("Parcel ID '%s' already exists.\n", id);
                    } else {
                        printf("Sender           : "); scanf("%49s", s);
                        printf("Receiver         : "); scanf("%49s", r);
                        do {
                            printf("Date (YYYY-MM-DD): "); scanf("%11s", dt);
                            if (!validateDate(dt)) printf("  Invalid date. Try again.\n");
                        } while (!validateDate(dt));
                        addParcel(id, s, r, dt);
                        Parcel *p = findParcel(id);
                        if (p) {
                            UndoNode *u = (UndoNode*)calloc(1, sizeof(UndoNode));
                            u->type = OP_ADD_P;
                            strncpy(u->p.id,       id, ID_LEN-1);
                            strncpy(u->p.sender,   s,  NM_LEN-1);
                            strncpy(u->p.receiver, r,  NM_LEN-1);
                            strncpy(u->p.date,     dt, DT_LEN-1);
                            strcpy(u->p.status, "Pending");
                            u->next = US.top; US.top = u; US.size++;
                            printf("Parcel '%s' added. (Undoable)\n", id);
                        }
                    }
                }
                else if (sub == 2) {
                    printf("Parcel ID: "); scanf("%19s", id);
                    Parcel *p = findParcel(id);
                    if (p) {
                        printf("+--------------------------------------------------+\n");
                        printf("| ID       : %-37s|\n", p->id);
                        printf("| Sender   : %-37s|\n", p->sender);
                        printf("| Receiver : %-37s|\n", p->receiver);
                        printf("| Date     : %-37s|\n", p->date);
                        printf("| Status   : %-37s|\n", p->status);
                        printf("+--------------------------------------------------+\n");
                    } else printf("Parcel '%s' not found.\n", id);
                }
                else if (sub == 3) {
                    printf("Parcel ID to update: "); scanf("%19s", id);
                    Parcel *p = findParcel(id);
                    if (!p) {
                        printf("Parcel '%s' not found.\n", id);
                    } else {
                        UndoNode *u = (UndoNode*)calloc(1, sizeof(UndoNode));
                        u->type = OP_UPD_P;
                        strncpy(u->p.id,          p->id,       ID_LEN-1);
                        strncpy(u->oldP.sender,   p->sender,   NM_LEN-1);
                        strncpy(u->oldP.receiver, p->receiver, NM_LEN-1);
                        strncpy(u->oldP.date,     p->date,     DT_LEN-1);
                        printf("New Sender           : "); scanf("%49s", p->sender);
                        printf("New Receiver         : "); scanf("%49s", p->receiver);
                        do {
                            printf("New Date (YYYY-MM-DD): "); scanf("%11s", p->date);
                            if (!validateDate(p->date)) printf("  Invalid date.\n");
                        } while (!validateDate(p->date));
                        AssignNode *an = findAssignment(id);
                        if (an) {
                            strncpy(an->sender,   p->sender,   NM_LEN-1);
                            strncpy(an->receiver, p->receiver, NM_LEN-1);
                            strncpy(an->date,     p->date,     DT_LEN-1);
                        }
                        u->next = US.top; US.top = u; US.size++;
                        printf("Parcel '%s' updated. (Undoable)\n", id);
                    }
                }
                else if (sub == 4) {
                    printf("Parcel ID to delete: "); scanf("%19s", id);
                    Parcel *p = findParcel(id);
                    if (!p) {
                        printf("Parcel '%s' not found.\n", id);
                    } else {
                        UndoNode *u = (UndoNode*)calloc(1, sizeof(UndoNode));
                        u->type = OP_DEL_P;
                        strncpy(u->p.id,       p->id,       ID_LEN-1);
                        strncpy(u->p.sender,   p->sender,   NM_LEN-1);
                        strncpy(u->p.receiver, p->receiver, NM_LEN-1);
                        strncpy(u->p.date,     p->date,     DT_LEN-1);
                        strncpy(u->p.status,   p->status,   ST_LEN-1);
                        removeAssignmentById(id);
                        deleteParcel(id);
                        u->next = US.top; US.top = u; US.size++;
                        printf("Parcel '%s' deleted. (Undoable)\n", id);
                    }
                }
                else if (sub == 5) {
                    if (!PL.head) { printf("No parcels in the system.\n"); }
                    else {
                        printf("\nAll Parcels -- oldest first [%d total]\n", PL.count);
                        printf("+------------+---------------+---------------+------------+-----------+\n");
                        printf("| ID         | Sender        | Receiver      | Date       | Status    |\n");
                        printf("+------------+---------------+---------------+------------+-----------+\n");
                        Parcel *t = PL.head;
                        while (t) {
                            printf("| %-10s | %-13s | %-13s | %-10s | %-9s |\n",
                                   t->id, t->sender, t->receiver, t->date, t->status);
                            t = t->next;
                        }
                        printf("+------------+---------------+---------------+------------+-----------+\n");
                    }
                }
                else if (sub == 6) {
                    if (!PL.tail) { printf("No parcels in the system.\n"); }
                    else {
                        printf("\nAll Parcels -- newest first [%d total]\n", PL.count);
                        printf("+------------+---------------+---------------+------------+-----------+\n");
                        printf("| ID         | Sender        | Receiver      | Date       | Status    |\n");
                        printf("+------------+---------------+---------------+------------+-----------+\n");
                        Parcel *t = PL.tail;
                        while (t) {
                            printf("| %-10s | %-13s | %-13s | %-10s | %-9s |\n",
                                   t->id, t->sender, t->receiver, t->date, t->status);
                            t = t->prev;
                        }
                        printf("+------------+---------------+---------------+------------+-----------+\n");
                    }
                }
                else if (sub == 7) { sortParcelsByDate(); }
                else if (sub != 0) printf("Invalid choice.\n");

                if (sub != 0) PAUSE();
            } while (sub != 0);
        }

        else if (ch == 2) {
            int sub;
            do {
                CLS();
                printf("+--------------------------------------------------+\n");
                printf("|  DRIVER MANAGEMENT                               |\n");
                printf("+==================================================+\n");
                printf("|  1.  Add Driver                                  |\n");
                printf("|  2.  Show Drivers  (forward)                     |\n");
                printf("|  3.  Show Drivers  (reverse)                     |\n");
                printf("|  4.  Show Driver Neighbours  (prev + next)       |\n");
                printf("|  5.  Delete Driver                               |\n");
                printf("|  6.  Sort by Name                                |\n");
                printf("|  0.  Back                                        |\n");
                printf("+--------------------------------------------------+\n");
                printf("Choice: ");
                if (scanf("%d", &sub) != 1) {
                    int c; while((c=getchar())!='\n'&&c!=EOF); sub = -1;
                }
                CLS();

                if (sub == 1) {
                    printf("Driver ID   : "); scanf("%19s", id);
                    printf("Driver Name : "); scanf("%49s", s);
                    int dup = 0;
                    if (DR.head) {
                        Driver *t = DR.head;
                        do { if(strcmp(t->id,id)==0){dup=1;break;} t=t->next; } while(t!=DR.head);
                    }
                    if (dup) { printf("Driver ID '%s' already exists.\n", id); }
                    else {
                        addDriver(id, s);
                        UndoNode *u = (UndoNode*)calloc(1, sizeof(UndoNode));
                        u->type = OP_ADD_D;
                        strncpy(u->dId,   id, ID_LEN-1);
                        strncpy(u->dName, s,  NM_LEN-1);
                        u->next = US.top; US.top = u; US.size++;
                        printf("Driver '%s' added. (Undoable)\n", id);
                    }
                }
                else if (sub == 2) {
                    if (!DR.head) { printf("No drivers in roster.\n"); }
                    else {
                        printf("\nDriver Roster -- forward order [%d]\n", DR.count);
                        printf("+--------------------+------------------------------+------+\n");
                        printf("| ID                 | Name                         | RR   |\n");
                        printf("+--------------------+------------------------------+------+\n");
                        Driver *t = DR.head;
                        do {
                            printf("| %-18s | %-28s | %-4s |\n",
                                   t->id, t->name, (t == DR.rr) ? "NEXT" : "");
                            t = t->next;
                        } while (t != DR.head);
                        printf("+--------------------+------------------------------+------+\n");
                        printf("  RR NEXT = next round-robin auto-assign target\n");
                    }
                }
                else if (sub == 3) {
                    if (!DR.head) { printf("No drivers in roster.\n"); }
                    else {
                        Driver *tail = DR.head->prev;
                        Driver *t    = tail;
                        printf("\nDriver Roster -- reverse order (latest first) [%d]\n", DR.count);
                        printf("+--------------------+------------------------------+\n");
                        printf("| ID                 | Name                         |\n");
                        printf("+--------------------+------------------------------+\n");
                        do {
                            printf("| %-18s | %-28s |\n", t->id, t->name);
                            t = t->prev;
                        } while (t != tail);
                        printf("+--------------------+------------------------------+\n");
                    }
                }
                else if (sub == 4) {
                    printf("Driver ID: "); scanf("%19s", id);
                    if (!DR.head) { printf("No drivers in roster.\n"); }
                    else {
                        Driver *d = DR.head;
                        do { if(strcmp(d->id,id)==0) break; d=d->next; } while(d!=DR.head);
                        if (strcmp(d->id, id) != 0) { printf("Driver '%s' not found.\n", id); }
                        else {
                            printf("\nNeighbours of '%s' (%s) in ring:\n", d->id, d->name);
                            if (d->next == d) {
                                printf("  Only driver -- both pointers point to self.\n");
                            } else {
                                printf("  PREV <-- %-12s (%s)\n", d->prev->id, d->prev->name);
                                printf("  SELF     %-12s (%s)\n", d->id,       d->name);
                                printf("  NEXT --> %-12s (%s)\n", d->next->id, d->next->name);
                            }
                        }
                    }
                }
                else if (sub == 5) {
                    printf("Driver ID to delete: "); scanf("%19s", id);
                    if (!DR.head) { printf("No drivers.\n"); }
                    else {
                        Driver *d = DR.head;
                        int found = 0;
                        do { if(strcmp(d->id,id)==0){found=1;break;} d=d->next; } while(d!=DR.head);
                        if (!found) { printf("Driver '%s' not found.\n", id); }
                        else {
                            UndoNode *u = (UndoNode*)calloc(1, sizeof(UndoNode));
                            u->type = OP_DEL_D;
                            strncpy(u->dId,   d->id,   ID_LEN-1);
                            strncpy(u->dName, d->name, NM_LEN-1);
                            deleteDriver(id);
                            u->next = US.top; US.top = u; US.size++;
                            printf("Driver '%s' deleted. (Undoable)\n", id);
                        }
                    }
                }
                else if (sub == 6) { sortDriversByName(); }
                else if (sub != 0) printf("Invalid choice.\n");

                if (sub != 0) PAUSE();
            } while (sub != 0);
        }

        else if (ch == 3) {
            int sub;
            do {
                CLS();
                printf("+---------------------------------------------+\n");
                printf("|  ASSIGNMENT MANAGEMENT                      |\n");
                printf("+=============================================+\n");
                printf("|  1.  Assign Parcel to Driver (manual)       |\n");
                printf("|  2.  Auto-Assign                            |\n");
                printf("|  3.  Show All Assignments  (oldest first)   |\n");
                printf("|  4.  Show All Assignments  (newest first)   |\n");
                printf("|  5.  Search Assignment by Parcel ID         |\n");
                printf("|  6.  Unassign Parcel                        |\n");
                printf("|  7.  Sort by Parcel ID                      |\n");
                printf("|  8.  Sort by Driver Name                    |\n");
                printf("|  0.  Back                                   |\n");
                printf("+---------------------------------------------+\n");
                printf("Choice: ");
                if (scanf("%d", &sub) != 1) {
                    int c; while((c=getchar())!='\n'&&c!=EOF); sub = -1;
                }
                CLS();

                if (sub == 1) {
                    printf("Parcel ID : "); scanf("%19s", id);
                    printf("Driver ID : "); scanf("%19s", did);
                    assignDriver(id, did);
                }
                else if (sub == 2) { autoAssign(); }
                else if (sub == 3) {
                    if (!AL.head) { printf("No assignments currently.\n"); }
                    else {
                        printf("\nAssignments -- oldest first [%d total]\n", AL.count);
                        printf("+------------------+------------------+---------------------+\n");
                        printf("| Parcel ID        | Driver ID        | Driver Name         |\n");
                        printf("+------------------+------------------+---------------------+\n");
                        AssignNode *t = AL.head;
                        while (t) {
                            printf("| %-16s | %-16s | %-19s |\n",
                                   t->parcelId, t->driverId, t->driverName);
                            t = t->next;
                        }
                        printf("+------------------+------------------+---------------------+\n");
                    }
                }
                else if (sub == 4) {
                    if (!AL.tail) { printf("No assignments currently.\n"); }
                    else {
                        printf("\nAssignments -- newest first [%d total]\n", AL.count);
                        printf("+------------------+------------------+---------------------+\n");
                        printf("| Parcel ID        | Driver ID        | Driver Name         |\n");
                        printf("+------------------+------------------+---------------------+\n");
                        AssignNode *t = AL.tail;
                        while (t) {
                            printf("| %-16s | %-16s | %-19s |\n",
                                   t->parcelId, t->driverId, t->driverName);
                            t = t->prev;
                        }
                        printf("+------------------+------------------+---------------------+\n");
                    }
                }
                else if (sub == 5) {
                    printf("Parcel ID to search: "); scanf("%19s", id);
                    AssignNode *an = findAssignment(id);
                    if (!an) {
                        printf("No assignment found for parcel '%s'.\n", id);
                    } else {
                        printf("+--------------------------------------------------+\n");
                        printf("| Parcel ID   : %-34s|\n", an->parcelId);
                        printf("| Driver ID   : %-34s|\n", an->driverId);
                        printf("| Driver Name : %-34s|\n", an->driverName);
                        printf("| Sender      : %-34s|\n", an->sender);
                        printf("| Receiver    : %-34s|\n", an->receiver);
                        printf("| Date        : %-34s|\n", an->date);
                        printf("+--------------------------------------------------+\n");
                    }
                }
                else if (sub == 6) {
                    printf("Parcel ID to unassign: "); scanf("%19s", id);
                    AssignNode *an = findAssignment(id);
                    if (!an) {
                        printf("No assignment found for parcel '%s'.\n", id);
                    } else {
                        UndoNode *u = (UndoNode*)calloc(1, sizeof(UndoNode));
                        u->type = OP_UNASSIGN;
                        strncpy(u->a.parcelId,   an->parcelId,   ID_LEN-1);
                        strncpy(u->a.driverId,   an->driverId,   ID_LEN-1);
                        strncpy(u->a.driverName, an->driverName, NM_LEN-1);
                        strncpy(u->a.sender,     an->sender,     NM_LEN-1);
                        strncpy(u->a.receiver,   an->receiver,   NM_LEN-1);
                        strncpy(u->a.date,       an->date,       DT_LEN-1);
                        u->next = US.top; US.top = u; US.size++;
                        removeAssignment(an);
                        Parcel *p = findParcel(id);
                        if (p) strncpy(p->status, "Pending", ST_LEN-1);
                        printf("'%s' unassigned -- back to Pending. (Undoable)\n", id);
                    }
                }
                else if (sub == 7) { sortAssignmentsByParcelId();   }
                else if (sub == 8) { sortAssignmentsByDriverName(); }
                else if (sub != 0) printf("Invalid choice.\n");

                if (sub != 0) PAUSE();
            } while (sub != 0);
        }

        else if (ch == 4) {
            int sub;
            do {
                CLS();
                printf("+---------------------------------------------+\n");
                printf("|  QUEUE MANAGEMENT                           |\n");
                printf("+=============================================+\n");
                printf("|  1.  View Full Queue                        |\n");
                printf("|  2.  Peek Next Parcel  (read only)          |\n");
                printf("|  3.  Mark Parcel Urgent  (move to front)    |\n");
                printf("|  0.  Back                                   |\n");
                printf("+---------------------------------------------+\n");
                printf("Choice: ");
                if (scanf("%d", &sub) != 1) {
                    int c; while((c=getchar())!='\n'&&c!=EOF); sub = -1;
                }
                CLS();

                if (sub == 1) {
                    if (PQ.size == 0) { printf("Queue is empty -- no pending parcels.\n"); }
                    else {
                        printf("\nPending Dispatch Queue [%d parcel(s)]\n", PQ.size);
                        printf("+-----+--------------------+\n");
                        printf("| Pos | Parcel ID          |\n");
                        printf("+-----+--------------------+\n");
                        for (int i = 0; i < PQ.size; i++) {
                            int idx = (PQ.front + i) % Q_CAP;
                            printf("|  %-3d| %-18s |\n", i+1, PQ.arr[idx]);
                        }
                        printf("+-----+--------------------+\n");
                    }
                }
                else if (sub == 2) {
                    if (PQ.size == 0) { printf("Queue is empty.\n"); }
                    else {
                        printf("Next for dispatch : %s\n", PQ.arr[PQ.front]);
                        printf("Total waiting     : %d\n", PQ.size);
                    }
                }
                else if (sub == 3) {
                    printf("Parcel ID to mark urgent: "); scanf("%19s", id);
                    int found   = 0;
                    int oldPos  = -1;
                    for (int i = 0; i < PQ.size; i++) {
                        if (strcmp(PQ.arr[(PQ.front+i)%Q_CAP], id) == 0) {
                            found  = 1;
                            oldPos = i;
                            break;
                        }
                    }
                    if (!found) {
                        printf("'%s' is not in the queue.\n", id);
                    } else if (oldPos == 0) {
                        printf("'%s' is already at the front of the queue.\n", id);
                    } else {
                        UndoNode *u = (UndoNode*)calloc(1, sizeof(UndoNode));
                        u->type         = OP_URGENT;
                        u->urgentOldPos = oldPos;
                        strncpy(u->p.id, id, ID_LEN-1);
                        u->next = US.top; US.top = u; US.size++;

                        qRemove(id);
                        enqueueFront(id);
                        printf("'%s' marked URGENT -- moved to front. (Undoable)\n", id);
                    }
                }
                else if (sub != 0) printf("Invalid choice.\n");

                if (sub != 0) PAUSE();
            } while (sub != 0);
        }

        else if (ch == 5) {
            int sub;
            do {
                CLS();
                printf("+---------------------------------------------+\n");
                printf("|  DISPATCH & RECEIVERS                       |\n");
                printf("+=============================================+\n");
                printf("|  1.  Dispatch Next Parcel  (Queue front)    |\n");
                printf("|  2.  Show All Receiver Details              |\n");
                printf("|  3.  Search Receiver by Parcel ID           |\n");
                printf("|  0.  Back                                   |\n");
                printf("+---------------------------------------------+\n");
                printf("Choice: ");
                if (scanf("%d", &sub) != 1) {
                    int c; while((c=getchar())!='\n'&&c!=EOF); sub = -1;
                }
                CLS();

                if (sub == 1) {
                    dispatchParcel();
                }
                else if (sub == 2) {
                    if (RV_n == 0) {
                        printf("No parcels have been dispatched yet.\n");
                    } else {
                        printf("\nReceiver Dispatch Log [%d record(s)]\n", RV_n);
                        printf("+------------+------------------+------------------+------------------+------------+\n");
                        printf("| #   Parcel | Receiver         | Sender           | Driver           | Date       |\n");
                        printf("+------------+------------------+------------------+------------------+------------+\n");
                        for (int i = 0; i < RV_n; i++) {
                            printf("| %-10s | %-16s | %-16s | %-16s | %-10s |\n",
                                   RV[i].parcelId,
                                   RV[i].receiverName,
                                   RV[i].senderName,
                                   RV[i].driverName,
                                   RV[i].date);
                        }
                        printf("+------------+------------------+------------------+------------------+------------+\n");
                        printf("  Array index 0..%d  |  O(1) random access  |  append-only log\n", RV_n-1);
                    }
                }
                else if (sub == 3) {
                    printf("Parcel ID to search: "); scanf("%19s", id);
                    int found = 0;
                    for (int i = 0; i < RV_n; i++) {
                        if (strcmp(RV[i].parcelId, id) == 0) {
                            printf("+--------------------------------------------------+\n");
                            printf("| Dispatch record [index %d]                        |\n", i);
                            printf("+--------------------------------------------------+\n");
                            printf("| Parcel ID    : %-33s|\n", RV[i].parcelId);
                            printf("| Receiver     : %-33s|\n", RV[i].receiverName);
                            printf("| Sender       : %-33s|\n", RV[i].senderName);
                            printf("| Driver       : %-33s|\n", RV[i].driverName);
                            printf("| Dispatch Date: %-33s|\n", RV[i].date);
                            printf("+--------------------------------------------------+\n");
                            found = 1;
                            break;
                        }
                    }
                    if (!found)
                        printf("No dispatch record found for parcel '%s'.\n", id);
                }
                else if (sub != 0) printf("Invalid choice.\n");

                if (sub != 0) PAUSE();
            } while (sub != 0);
        }

        else if (ch == 6) {
            int sub;
            do {
                CLS();
                printf("+---------------------------------------------+\n");
                printf("|  DELIVERY MANAGEMENT                        |\n");
                printf("+=============================================+\n");
                printf("|  1.  Receiver Delivery Confirm              |\n");
                printf("|  2.  Show Delivered Archive  (LIFO)         |\n");
                printf("|  3.  Show Confirmed Receivers               |\n");
                printf("|  4.  Search Confirmed Receiver by ID        |\n");
                printf("|  0.  Back                                   |\n");
                printf("+---------------------------------------------+\n");
                printf("Choice: ");
                if (scanf("%d", &sub) != 1) {
                    int c; while((c=getchar())!='\n'&&c!=EOF); sub = -1;
                }
                CLS();

                if (sub == 1) {
                    confirmDelivery();
                }
                else if (sub == 2) {
                    if (!DS.top) { printf("No deliveries recorded yet.\n"); }
                    else {
                        printf("\nDelivered Archive -- most recent first [%d]\n", DS.size);
                        printf("+------------+----------------+----------------+------------+\n");
                        printf("| ID         | Sender         | Receiver       | Date       |\n");
                        printf("+------------+----------------+----------------+------------+\n");
                        DelivNode *t = DS.top;
                        while (t) {
                            printf("| %-10s | %-14s | %-14s | %-10s |\n",
                                   t->id, t->sender, t->receiver, t->date);
                            t = t->next;
                        }
                        printf("+------------+----------------+----------------+------------+\n");
                    }
                }
                else if (sub == 3) {
                    if (CR_n == 0) {
                        printf("No confirmed deliveries recorded yet.\n");
                    } else {
                        printf("\nConfirmed Receiver Log [%d record(s)]\n", CR_n);
                        printf("+-----+------------+--------------------+--------------------+------------+\n");
                        printf("| No. | Parcel ID  | Receiver           | Sender             | Date       |\n");
                        printf("+-----+------------+--------------------+--------------------+------------+\n");
                        for (int i = 0; i < CR_n; i++) {
                            printf("| %-3d | %-10s | %-18s | %-18s | %-10s |\n",
                                   i + 1,
                                   CR[i].parcelId,
                                   CR[i].receiverName,
                                   CR[i].senderName,
                                   CR[i].confirmedDate);
                        }
                        printf("+-----+------------+--------------------+--------------------+------------+\n");
                        printf("  Array index 0..%d  |  O(1) access  |  append-only log\n", CR_n-1);
                    }
                }
                else if (sub == 4) {
                    printf("Parcel ID to search: "); scanf("%19s", id);
                    int found = 0;
                    for (int i = 0; i < CR_n; i++) {
                        if (strcmp(CR[i].parcelId, id) == 0) {
                            printf("+--------------------------------------------------+\n");
                            printf("| Confirmed receiver record [index %d]              |\n", i);
                            printf("+--------------------------------------------------+\n");
                            printf("| Parcel ID      : %-31s|\n", CR[i].parcelId);
                            printf("| Receiver       : %-31s|\n", CR[i].receiverName);
                            printf("| Sender         : %-31s|\n", CR[i].senderName);
                            printf("| Confirmed Date : %-31s|\n", CR[i].confirmedDate);
                            printf("+--------------------------------------------------+\n");
                            found = 1;
                            break;
                        }
                    }
                    if (!found)
                        printf("No confirmed delivery record for parcel '%s'.\n", id);
                }
                else if (sub != 0) printf("Invalid choice.\n");

                if (sub != 0) PAUSE();
            } while (sub != 0);
        }

        else if (ch == 7) {
            CLS();
            undoAction();
            PAUSE();
        }

        else if (ch == 0) { printf("Goodbye!\n"); }
        else if (ch != -1) { printf("Invalid choice.\n"); PAUSE(); }

    } while (ch != 0);

    Parcel *pc = PL.head;
    while (pc) { Parcel *n = pc->next; free(pc); pc = n; }

    if (DR.head) {
        DR.head->prev->next = NULL;
        Driver *dc = DR.head;
        while (dc) { Driver *n = dc->next; free(dc); dc = n; }
    }

    AssignNode *ac = AL.head;
    while (ac) { AssignNode *n = ac->next; free(ac); ac = n; }

    UndoNode *un = US.top;
    while (un) { UndoNode *n = un->next; free(un); un = n; }

    DelivNode *dn = DS.top;
    while (dn) { DelivNode *n = dn->next; free(dn); dn = n; }

    return 0;
}



