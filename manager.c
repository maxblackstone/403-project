// All libararies and header files to include
#include <fcntl.h>
#include <inttypes.h>
#include <math.h>
#include <pthread.h>
#include <semaphore.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "carpark.h"

// Definitions
#define MEMORYNAME "PARKING"

#define NUMBER_OF_ENTRANCES 5
#define NUMBER_OF_LEVELS 5
#define NUMBER_OF_EXITS 5
#define SPACES_PER_LEVEL 20

// High level variables
int shm_fd;
void *shm;
htab_t h;

// Argument struct
struct arg_struct
{
    int arg1;
};

// Alarm Struct
struct level_stats
{
    volatile signed int temperature;
    volatile char alarm_status;
};

// Entrances
// struct LicensePlateReader *lpr;
// struct BoomGate *bg;
// struct InformationSign *is;

struct Entrance *entrance[NUMBER_OF_ENTRANCES];
struct Level *level[NUMBER_OF_LEVELS];
struct Exit_mem *ex[NUMBER_OF_EXITS];

struct LicensePlateReader *entlpr[NUMBER_OF_ENTRANCES];
struct BoomGate *entbg[NUMBER_OF_ENTRANCES];
struct InformationSign *entis[NUMBER_OF_ENTRANCES];

struct LicensePlateReader *lvllpr[NUMBER_OF_LEVELS];

struct LicensePlateReader *exlpr[NUMBER_OF_EXITS];
struct BoomGate *exbg[NUMBER_OF_EXITS];

struct TempSensor *temp_sensors[NUMBER_OF_LEVELS];
struct level_stats *levelstats[NUMBER_OF_LEVELS];

int LevelCapacity[5] = {0, 0, 0, 0, 0};
pthread_mutex_t LevelCapacityMutex;
pthread_cond_t LevelCapacityCond;

// mutex and cond for billing thread
pthread_mutex_t BillingMutex = PTHREAD_MUTEX_INITIALIZER;
pthread_cond_t BillingCond = PTHREAD_COND_INITIALIZER;
int NoBillingTasks = 0;
bill_task_t *BillingTasks = NULL;
bill_task_t *LastBillingTasks = NULL;
double revenue = 0;

//<---------------MANAGER CODE--------------->

void *OperateEntrance(void *arguments)
{

    struct arg_struct *args = arguments;
    int EntranceNumber = args->arg1;

    struct LicensePlateReader *lpr = entlpr[EntranceNumber];
    struct BoomGate *bg = entbg[EntranceNumber];
    struct InformationSign *is = entis[EntranceNumber];

    pthread_mutex_lock(&lpr->Mutex);

    for (;;)
    {

        // Wait for the plate to be read
        pthread_cond_wait(&lpr->Cond, &lpr->Mutex);
        // Read the plate
        char *plate = lpr->Plate;
        // Search for the plate in the hashtable
        car_t *searchResult = htab_find(&h, plate);
        // pthread_mutex_unlock(&LevelCapacityMutex);
        // pthread_cond_signal(&LevelCapacityCond);

        if (searchResult != NULL)
        {
            bool foundLevel = false;
            if (searchResult->CurrentLevel != 0)
            {
                foundLevel = false; 
            } else 
            {
                struct timespec entTime;
                clock_gettime(CLOCK_MONOTONIC, &entTime);
                searchResult->EntranceTime = entTime;
                // Try and assign level
            
                for (int i = 0; i < NUMBER_OF_LEVELS; i++)
                {
                    if (LevelCapacity[i] < SPACES_PER_LEVEL)
                    {
                        searchResult->CurrentLevel = i + 1;
                        LevelCapacity[i] += 1;
                        foundLevel = true;
                        break;
                    }
                }
            }

            if (foundLevel)
            {
                // Go ahead with entrance procedures
                //  Display level on information sign
                pthread_mutex_lock(&is->Mutex);
                is->Display = searchResult->CurrentLevel + '0'; // Tell car to go to level 1
                pthread_mutex_unlock(&is->Mutex);
                pthread_cond_signal(&is->Cond);

                // Signal the boomgate to open
                // printf("Opening boomgate\n");
                pthread_mutex_lock(&bg->Mutex);
                bg->Status = 'R';
                pthread_mutex_unlock(&bg->Mutex);
                pthread_cond_broadcast(&bg->Cond);

                pthread_mutex_lock(&bg->Mutex);

                /* ----- Wait for the boomgate to singal open ----- */
                while (bg->Status != 'O')
                {
                    pthread_cond_wait(&bg->Cond, &bg->Mutex);
                }
                pthread_mutex_unlock(&bg->Mutex);
                usleep(20000); // Wait 20ms

                // Signal the boomgate to close
                // printf("Closing boomgate\n");
                bg->Status = 'L';
                pthread_mutex_unlock(&bg->Mutex);
                pthread_cond_broadcast(&bg->Cond);
            }
            else
            {
                // Deny Entry, level full
                //  Display F on information sign
                pthread_mutex_lock(&is->Mutex);
                is->Display = 'F'; // Tell car to leave
                pthread_mutex_unlock(&is->Mutex);
                pthread_cond_signal(&is->Cond);
            }
        }
        else
        {
            // Car not found, deny entry
            // printf("Car with plate %s is denied entry\n", plate);

            // Display X on information sign
            pthread_mutex_lock(&is->Mutex);
            is->Display = 'X'; // Tell car to leave
            pthread_mutex_unlock(&is->Mutex);
            pthread_cond_signal(&is->Cond);
        }

        plate = NULL;
    }
}

void *OperateExit(void *arguments)
{
    struct arg_struct *args = arguments;
    int ExitNumber = args->arg1;

    struct LicensePlateReader *lpr = exlpr[ExitNumber];
    struct BoomGate *bg = exbg[ExitNumber];

    for (;;)
    {
        pthread_mutex_lock(&lpr->Mutex);
        // Wait for the plate to be read
        pthread_cond_wait(&lpr->Cond, &lpr->Mutex);
        // Read the plate
        char *plate = lpr->Plate;

        // Boomgate sequence
        pthread_mutex_lock(&bg->Mutex);
        bg->Status = 'R';
        pthread_cond_broadcast(&bg->Cond);
        // printf("Boomgate %d: BROADCASTING STATUS %c\n", ExitNumber + 1, bg->Status);
        pthread_mutex_unlock(&lpr->Mutex);

        /* ----- Wait for the boomgate to singal open ----- */
        while (bg->Status != 'O')
        {
            pthread_cond_wait(&bg->Cond, &bg->Mutex);
        }
        pthread_mutex_unlock(&bg->Mutex);
        usleep(20000); // Wait 20ms

        // Signal the boomgate to close
        // printf("Closing Exit boomgate\n");
        pthread_mutex_lock(&bg->Mutex);
        bg->Status = 'L';
        pthread_cond_broadcast(&bg->Cond);
        pthread_mutex_unlock(&bg->Mutex);

        // Search for the plate in the hashtable
        // printf("Execute Search: %s\n", plate);
        car_t *searchResult = htab_find(&h, plate);
        add_bill_task(searchResult);

        // printf("Exit: subtract from level %d capacity\n", searchResult->CurrentLevel);
        //  Detect what level the car was at and then -1 car from that level
        LevelCapacity[searchResult->CurrentLevel - 1] -= 1;
        // pthread_mutex_lock(&LevelCapacityMutex);
        // pthread_mutex_unlock(&LevelCapacityMutex);
    }
}

//<---------------Display Code--------------->
void *StatusDisplay(void *arg)
{
    (void)arg;
    for (;;)
    {
        system("clear");
        // Display status of parking structure
        printf("<-----Parking Structure Display-----> Total Revenue: $%.2f\n", revenue);
        for (int i = 0; i < NUMBER_OF_ENTRANCES; i++)
        {
            printf("Entrance: %d Boom Gate: %c Information Sign: %c LPR: %s", i + 1, entbg[i]->Status, entis[i]->Display, entlpr[i]->Plate);
            printf("\n");
        }
        printf("\n");
        for (int i = 0; i < NUMBER_OF_LEVELS; i++)
        {
            printf("Level: %d Capacity: %d/%d Temp: %d LPR: %s Alarm Status: %d", i + 1, LevelCapacity[i], SPACES_PER_LEVEL, levelstats[i]->temperature, lvllpr[i]->Plate, levelstats[i]->alarm_status);
            printf("\n");
        }
        printf("\n");
        for (int i = 0; i < NUMBER_OF_EXITS; i++)
        {
            printf("Exit: %d Boom Gate: %c LPR: %s", i + 1, exbg[i]->Status, exlpr[i]->Plate);
            printf("\n");
        }

        usleep(50000);
    }
}

//<---------------Hashtable Code--------------->
htab_t InitialiseHash()
{
    htab_t h;
    if (!htab_init(&h, 100))
    {
        printf("failed to initialise hash table\n");
        // return EXIT_FAILURE;
    }

    FILE *fp;
    char buff[8];
    struct timespec entTime;

    fp = fopen("plates.txt", "r");

    while (fgets(buff, 8, fp) != NULL)
    {
        buff[strcspn(buff, "\n")] = 0;
        htab_add(&h, buff, 0, entTime);
    }
    fclose(fp);
    return h;
}

// Initialise a new hash table with n buckets.
// pre: true
// post: (return == false AND allocation of table failed)
//       OR (all buckets are null pointers)
bool htab_init(htab_t *h, size_t n)
{
    h->size = n;
    h->buckets = (car_t **)calloc(n, sizeof(car_t *));
    return h->buckets != 0;
}

// The Bernstein hash function.
// A very fast hash function that works well in practice.
size_t djb_hash(char *s)
{
    size_t hash = 5381;
    int c;
    while ((c = *s++) != '\0')
    {
        // hash = hash * 33 + c
        hash = ((hash << 5) + hash) + c;
    }
    return hash;
}

// Calculate the offset for the bucket for key in hash table.
size_t htab_index(htab_t *h, char *NumberPlate)
{
    return djb_hash(NumberPlate) % h->size;
}

// Find pointer to head of list for key in hash table.
car_t *htab_bucket(htab_t *h, char *NumberPlate)
{
    return h->buckets[htab_index(h, NumberPlate)];
}

// Find an item for key in hash table.
// pre: true
// post: (return == NULL AND item not found)
//       OR (strcmp(return->key, key) == 0)
car_t *htab_find(htab_t *h, char *NumberPlate)
{
    for (car_t *i = htab_bucket(h, NumberPlate); i != NULL; i = i->next)
    {
        if (strcmp(i->NumberPlate, NumberPlate) == 0)
        { // found the key
            return i;
        }
    }
    return NULL;
}

// Add a key with value to the hash table.
// pre: htab_find(h, key) == NULL
// post: (return == false AND allocation of new item failed)
//       OR (htab_find(h, key) != NULL)
bool htab_add(htab_t *h, char *NumberPlate, int CurrentLevel, struct timespec EntranceTime)
{
    // allocate new item
    car_t *newhead = (car_t *)malloc(sizeof(car_t));
    if (newhead == NULL)
    {
        return false;
    }
    strncpy(newhead->NumberPlate, NumberPlate, 8);
    newhead->CurrentLevel = CurrentLevel;
    newhead->EntranceTime = EntranceTime;

    // hash key and place item in appropriate bucket
    size_t bucket = htab_index(h, NumberPlate);
    newhead->next = h->buckets[bucket];
    h->buckets[bucket] = newhead;
    return true;
}

// Delete an item with key from the hash table.
// pre: htab_find(h, key) != NULL
// post: htab_find(h, key) == NULL
void htab_delete(htab_t *h, char *NumberPlate)
{
    car_t *head = htab_bucket(h, NumberPlate);
    car_t *current = head;
    car_t *previous = NULL;
    while (current != NULL)
    {
        if (strcmp(current->NumberPlate, NumberPlate) == 0)
        {
            if (previous == NULL)
            { // first item in list
                h->buckets[htab_index(h, NumberPlate)] = current->next;
            }
            else
            {
                previous->next = current->next;
            }
            free(current);
            break;
        }
        previous = current;
        current = current->next;
    }
}

// Destroy an initialised hash table.
// pre: htab_init(h)
// post: all memory for hash table is released
void htab_destroy(htab_t *h)
{
    // free linked lists
    for (size_t i = 0; i < h->size; ++i)
    {
        car_t *bucket = h->buckets[i];
        while (bucket != NULL)
        {
            car_t *next = bucket->next;
            free(bucket);
            bucket = next;
        }
    }

    // free buckets array
    free(h->buckets);
    h->buckets = NULL;
    h->size = 0;
}

void *thread_search(void *td_void)
{
    struct tdata *td = td_void;
    htab_t *h = td->h;
    int search = td->search;

    for (int i = td->begin; i < td->end; i++)
    {
        for (car_t *bucket = h->buckets[i]; bucket != NULL; bucket = bucket->next)
        {
            if (bucket->CurrentLevel == search)
                printf("%s ", bucket->NumberPlate);
        }
    }

    return NULL;
}

// Iterates through each bucket of hashtable 'h', printing out keys with value 'search'
// pre: htab_init(h)
// post: each key with value 'search' has been printed to stdout
void htab_search_value(htab_t *h, int search)
{
    const int THREADS = 2;

    pthread_t threads[THREADS];
    struct tdata threaddata[THREADS];
    for (int i = 0; i < THREADS; i++)
    {
        threaddata[i].h = h;
        threaddata[i].search = search;
        threaddata[i].begin = i * h->size / THREADS;
        threaddata[i].end = (i + 1) * h->size / THREADS;
        pthread_create(&threads[i], NULL, thread_search, &threaddata[i]);
    }

    for (int i = 0; i < THREADS; i++)
    {
        pthread_join(threads[i], NULL);
    }

    /*
    for (size_t i = 0; i < h->size; ++i)
    {
        for (item_t *bucket = h->buckets[i]; bucket != NULL; bucket = bucket->next) {
            if (bucket->value == search) printf("%s ", bucket->key);
        }
    }
    */
    printf("\n");
}

// Billing

void add_bill_task(car_t *car)
{
    bill_task_t *a_task;
    a_task = (bill_task_t *)malloc(sizeof(bill_task_t));
    if (!a_task)
    { /* malloc failed?? */
        fprintf(stderr, "bill task: out of memory\n");
        exit(1);
    }
    /* lock the mutex, to assure exclusive access to the list */
    pthread_mutex_lock(&BillingMutex);

    a_task->car = car;

    /* add new car to the end of the list, updating list */
    /* pointers as required */
    if (NoBillingTasks == 0)
    { /* special case - list is empty */
        BillingTasks = a_task;
        LastBillingTasks = a_task;
    }
    else
    {
        LastBillingTasks->next = a_task;
        LastBillingTasks = a_task;
    }

    /* increase total number of pending cars by one. */
    NoBillingTasks++;

    /* unlock mutex */
    pthread_mutex_unlock(&BillingMutex);

    /* signal the condition variable that the car is at the entrance */
    pthread_cond_signal(&BillingCond);
}

bill_task_t *get_bill()
{
    bill_task_t *a_task;

    if (NoBillingTasks > 0)
    {
        a_task = BillingTasks;
        BillingTasks = a_task->next;
        if (BillingTasks == NULL)
        {
            LastBillingTasks = NULL;
        }
        NoBillingTasks--;
    }
    else
    {
        a_task = NULL;
    }

    return a_task;
}

void billing(bill_task_t *a_task)
{
    // calculate the money
    // open billing txt
    FILE *fp;
    // billing.txt
    fp = fopen("billing.txt", "a");

    car_t *car = a_task->car;

    struct timespec EntranceTime = car->EntranceTime;
    struct timespec exitTime;
    clock_gettime(CLOCK_MONOTONIC, &exitTime);
    // bill
    float bill = (floor((float)(exitTime.tv_sec - EntranceTime.tv_sec) * 1000.0f + (exitTime.tv_nsec - EntranceTime.tv_nsec) / 1000000.0f)) * 0.05;

    revenue += bill;

    // writing the license and the bill
    fprintf(fp, "%s $%.2f\n", car->NumberPlate, bill);

    fclose(fp);
}

void *handle_billing(void *arg)
{
    (void)arg;
    bill_task_t *a_task;
    pthread_mutex_lock(&BillingMutex);

    for (;;)
    {
        if (NoBillingTasks > 0)
        {
            a_task = get_bill();
            if (a_task)
            {
                billing(a_task);
                pthread_mutex_unlock(&BillingMutex);
                free(a_task);
                pthread_mutex_lock(&BillingMutex);
            }
        }
        else
        {
            pthread_cond_wait(&BillingCond, &BillingMutex);
        }
    }
}

// Main function to run first (sets up and then runs the manager)
int main()
{
    // Initialise Hash Table
    h = InitialiseHash();

    // Open Memory
    shm_fd = shm_open(MEMORYNAME, O_RDWR, 0);
    shm = mmap(0, 2920, PROT_READ | PROT_WRITE, MAP_SHARED, shm_fd, 0);

    // Allocate Threads

    // Setup threading
    pthread_t *entrancethreads = malloc(sizeof(pthread_t) * (NUMBER_OF_ENTRANCES));
    pthread_t *exitthreads = malloc(sizeof(pthread_t) * (NUMBER_OF_EXITS));
    pthread_t *displaythread = malloc(sizeof(pthread_t));
    pthread_t *billing_thread = malloc(sizeof(pthread_t) * (NUMBER_OF_EXITS));

    struct arg_struct ent_args[NUMBER_OF_ENTRANCES];
    struct arg_struct ex_args[NUMBER_OF_EXITS];

    // Create threads
    for (int i = 0; i < NUMBER_OF_ENTRANCES; i++)
    {
        entlpr[i] = shm + (i * 288);
        entbg[i] = shm + 96 + (i * 288);
        entis[i] = shm + 192 + (i * 288);

        ent_args[i].arg1 = i;
        pthread_create(entrancethreads, NULL, OperateEntrance, (void *)&ent_args[i]);
    }

    for (int i = 0; i < NUMBER_OF_LEVELS; i++)
    {
        lvllpr[i] = shm + 2400 + (i * 104);
        levelstats[i] = shm + 2496 + (i * 104);

        levelstats[i]->alarm_status = 0;
    }

    for (int i = 0; i < NUMBER_OF_EXITS; i++)
    {
        exlpr[i] = shm + 1440 + (i * 192);
        exbg[i] = shm + 1536 + (i * 192);

        ex_args[i].arg1 = i;
        pthread_create(exitthreads, NULL, OperateExit, (void *)&ex_args[i]);

        pthread_create(billing_thread + i, NULL, handle_billing, NULL);
    }

    pthread_create(displaythread, NULL, StatusDisplay, NULL);

    *(char *)(shm + 2919) = 0;
    free(billing_thread);
    pthread_join(*entrancethreads, NULL);
    pthread_join(*exitthreads, NULL);
    pthread_join(*displaythread, NULL);
}