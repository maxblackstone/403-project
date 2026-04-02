#ifndef __CARPARK_H_
#define __CARPARK_H_

// CURRENT FUNCTIONALITY
// 1. Plates are generated
// 2. Plates are sent to a queue
// 3. The queue is read by the LPR, then plate is removed from queue
// 4. Manager sees the plate entered into
//    memory by the LPR.
// 5. Manager checks if plate is valid (not implemented)
// 6. Manager will just spit out not accepted or whatever at the moment

// structs
struct timespec exitTime;
struct timespec entTime;

//  For Entrances/Exits/Levels
struct LicensePlateReader
{
    pthread_mutex_t Mutex;
    pthread_cond_t Cond;
    char Plate[6];
};
// For Entrances/Exits
struct BoomGate
{
    pthread_mutex_t Mutex;
    pthread_cond_t Cond;
    char Status;
};
// For Entrances
struct InformationSign
{
    pthread_mutex_t Mutex;
    pthread_cond_t Cond;
    char Display;
};

// For Levels
struct TempSensor
{
    signed int Temperature;
};
// For Levels
struct Alarm
{
    int AlarmActive;
};

struct Entrance
{
    struct LicensePlateReader LPR;
    struct BoomGate BG;
    struct InformationSign IS;
};

struct Level
{
    struct LicensePlateReader LPR;
    struct TempSensor TS;
    struct Alarm AL;
};

struct Exit
{
    struct LicensePlateReader LPR;
    struct BoomGate BG;
};

// For Cars
typedef struct Car car_t;
struct Car
{
    char NumberPlate[6];
    int CurrentLevel;
    struct timespec EntranceTime;
    car_t *next;
};

// A hash table mapping a string to an integer.
typedef struct htab htab_t;
struct htab
{
    car_t **buckets;
    size_t size;
};

struct tdata
{
    htab_t *h;
    int begin, end;
    int search;
};

typedef struct bill_task
{
    car_t *car;
    struct bill_task *next;
} bill_task_t;

// Manager
void *OperateEntrance(void *arg);
void *OperateExit(void *arg);
void *display();
htab_t InitialiseHash();

// Simulator
void *GenerateCars();
void insertIntoQueue(char *x);
// void *Car(char *plate);

void *OperateEntranceLPR(void *arg);
void *OperateBoomgate(void *arg);
void shareThreads(void *platereader, void *boomgate);

// Hashtable
void item_print(car_t *i);
bool htab_init(htab_t *h, size_t n);
size_t djb_hash(char *s);
size_t htab_index(htab_t *h, char *NumberPlate);
car_t *htab_bucket(htab_t *h, char *NumberPlate);
car_t *htab_find(htab_t *h, char *NumberPlate);
bool htab_add(htab_t *h, char *NumberPlate, int CurrentLevel, struct timespec EntranceTime);
void htab_print(htab_t *h);
void htab_delete(htab_t *h, char *NumberPlate);
void htab_destroy(htab_t *h);
void *thread_search(void *td_void);
void htab_search_value(htab_t *h, int search);

// Billing
void add_bill_task(car_t *car);
bill_task_t *get_bill();
void billing(bill_task_t *a_task);
void *handle_billing(void *arg);

#endif