// All libraries and header files to include
#include <ctype.h>
#include <fcntl.h>
#include <pthread.h>
#include <semaphore.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include "carpark.h"

// Definitions
#define MEMORYNAME "PARKING"

#define NUMBER_OF_STORED_PLATES 100
#define MAX_SIMULATED_CARS 150
#define NUMBER_OF_ENTRANCES 5
#define NUMBER_OF_LEVELS 5
#define NUMBER_OF_EXITS 5
#define SPACES_PER_LEVEL 20

// For triggering a fire
#define FORCE_FIRE_AFTER 20
int force_fire;

void *shm;
int keep_running;
int cars_in;
// char plates[NUMBER_OF_STORED_PLATES][6];

// Calls to rand() should be protected with a mutex as rand() accesses a global variable containing the current random seed
pthread_mutex_t RandMutex = PTHREAD_MUTEX_INITIALIZER;

struct Entrance *ent[NUMBER_OF_ENTRANCES];
struct Level *lvl[NUMBER_OF_LEVELS];
struct Exit_mem *ex[NUMBER_OF_EXITS];

struct LicensePlateReader *entlpr[NUMBER_OF_ENTRANCES];
struct BoomGate *entbg[NUMBER_OF_ENTRANCES];
struct InformationSign *entis[NUMBER_OF_ENTRANCES];

struct LicensePlateReader *lvllpr[NUMBER_OF_LEVELS];
struct TempSensor *temp_sensors[NUMBER_OF_LEVELS];

struct LicensePlateReader *exlpr[NUMBER_OF_EXITS];
struct BoomGate *exbg[NUMBER_OF_EXITS];

typedef struct Queue_struct Queue;

struct Queue_struct
{
    char Plate[6];
    Queue *next;
};

pthread_mutex_t car_mutex;
pthread_cond_t car_cond;

int num_cars = 0; /* number of pending requests, initially none */

struct Car2
{
    char *plate;       /* number of the request                  */
    struct Car2 *next; /* pointer to next request, NULL if none. */
};

struct Car2 *cars = NULL;     /* head of linked list of requests. */
struct Car2 *last_car = NULL; /* pointer to last request.         */

Queue *ent_queue[NUMBER_OF_ENTRANCES];
Queue *ex_queue[NUMBER_OF_EXITS];

char *GetPlate()
{
    pthread_mutex_lock(&RandMutex);
    int choice = rand() % 2;
    // char plate[6];
    char *plate = malloc(6);

    if (choice == 0)
    {
        // Choose a random licence plate from plates.txt
        // CAN FIX THIS LATER, A BETTER IMPLEMENTATION WOULD BE TO READ THE FILE ONCE AND STORE THE PLATES IN AN ARRAY
        FILE *fp = fopen("plates.txt", "r");
        int line = rand() % 100; // Choose a random line, the file is 100 lines long
        for (int i = 0; i < line; i++)
        {
            fscanf(fp, "%s", plate);
        }
        fclose(fp);
    }
    else
    {
        for (int i = 0; i < 3; i++)
        {
            plate[i] = (rand() % 10) + '0';
        }
        for (int i = 3; i < 6; i++)
        {
            plate[i] = (rand() % 26) + 'A';
        }
    }
    pthread_mutex_unlock(&RandMutex);
    return plate;
}

// Returns 0 if the car is denied access, otherwise the level the car intends to park on
int RespondToSignInfo(char Display, char *plate, bool print)
{
    int level;
    if (Display == 'X')
    {
        if (print)
        {
            printf("Car %.6s: denied, not authorised\n", plate);
        }
        level = 0;
    }
    else if (Display == 'F')
    {
        if (print)
        {
            printf("Car %.6s: denied, carpark full\n", plate);
        }
        level = 0;
    }
    else if (!isdigit(Display)) // handle other letters being displayed
    {
        // if (print)
        //{
        printf("Car %.6s: Evacuate, don't enter: %c\n", plate, Display);
        //}
        level = 0;
    }
    else
    {
        level = Display - '0'; // Store level digit character as an int
        if (level <= NUMBER_OF_LEVELS)
        {
            if (print)
            {
                printf("Car %.6s: proceeding to level %d\n", plate, level);
            }
        }
        else // handle out of bounds level to avoid segfaults
        {
            pthread_mutex_lock(&RandMutex);
            level = (rand() % NUMBER_OF_LEVELS) + 1;
            pthread_mutex_unlock(&RandMutex);
            if (print)
            {
                printf("Car %.6s: level given exceeds number of levels, choosing level: %d\n", plate, level);
            }
        }
    }
    return level;
}

void AddToQueue(char *plate, Queue **current_queue)
{
    // Create new queue node to add to queue
    Queue *new_queue = (Queue *)malloc(sizeof(Queue));
    if (new_queue == NULL)
    {
        fprintf(stderr, "Queuing error: failed to allocate memory for queue with car %s\n", plate);
        exit(1);
    }
    // Add new plate to end of queue
    memcpy(new_queue->Plate, plate, 6);
    new_queue->next = *current_queue;
    *current_queue = new_queue;
}

bool ImAtFrontOfQueue(char *plate, Queue **current_queue)
{
    if ((*current_queue)->next == NULL) // Are we at the front of the queue?
    {
        if (strncmp((*current_queue)->Plate, plate, 6) == 0) // Is my car the one at the front?
        {
            return true; // Break out of the wait loop
        }
        else
        {
            return false;
        }
    }
    else // Keep going down the queue until the start of the queue is reached
    {
        return ImAtFrontOfQueue(plate, &(*current_queue)->next);
    }
}

void RemoveFromQueue(char *plate, Queue **current_queue)
{
    if ((*current_queue)->next == NULL) // Are we at the front of the queue?
    {
        (*current_queue) = NULL; // Remove my car from the front of the queue
        free(*current_queue);
        // if (strncmp((*current_queue)->Plate, plate, 6) == 0) // Is my car the one at the front?
        // {
        //     (*current_queue) = NULL; // Remove my car from the front of the queue
        //     free(*current_queue);
        // }
        // else
        // {
        //     // Do nothing, already removed from queue
        //     // fprintf(stderr, "Queuing error: car %.6s not at the front, %.6s is at the front", plate, (*current_queue)->Plate);
        //     // exit(1);
        // }
    }
    else // Keep going down the queue until the start of the queue is reached
    {
        RemoveFromQueue(plate, &(*current_queue)->next);
    }
}

void *Car(void *arg)
{
    // Options:
    // 1. Generate 100ish car threads at the start, then one by one allow them to start with a cond_signal, loop through is_running to remove old ones and start new ones
    // 2. Generate threads one at a time, detatch them and have them finish on their own
    // 3. Create a job queue, have a thread pool of 100ish threads, the worker threads are then assigned new car jobs
    // 4. This might be similar to 3, have the car thread 'restart' and just run again but with a new plate each time

    struct Car2 *my_car = (struct Car2 *)arg;

    char *my_plate = my_car->plate; // Get the plate number from the argument
    int level = 0;                  // Initialise level variable

    // It doesn't make a difference when the car makes its random choices, it is easier to initialise them all in one go.
    // Calls to rand() should be protected with a mutex as rand() accesses a global variable containing the current random seed
    pthread_mutex_lock(&RandMutex);
    int en_num = rand() % NUMBER_OF_ENTRANCES; // Choose a random entrance
    int park_time = rand() % 9900 + 100;       // Choose a random amount of time to park, from 100 to 10000ms
    int ex_num = rand() % NUMBER_OF_EXITS;     // Choose a random exit
    pthread_mutex_unlock(&RandMutex);

    struct LicensePlateReader *lpr = &ent[en_num]->LPR;
    struct BoomGate *bg = &ent[en_num]->BG;
    struct InformationSign *is = &ent[en_num]->IS;
    struct LicensePlateReader *ex_lpr = exlpr[ex_num];
    struct BoomGate *ex_bg = exbg[ex_num];

    /* ----- Queue at entrance ----- */
    printf("Car %.6s: queuing at entrance %d\n", my_plate, en_num + 1); //
    pthread_mutex_lock(&bg->Mutex);                                     //
    AddToQueue(my_plate, &ent_queue[en_num]);                           // Add my plate to the entrance queue
    // If the boomgate is not closed or the car is not at the front of the queue, wait
    // IE, only stop waiting once the boomgate is closed and my car is at the front of the queue
    while (bg->Status != 'C' || !ImAtFrontOfQueue(my_plate, &ent_queue[en_num])) //
    {                                                                            //
        pthread_cond_wait(&bg->Cond, &bg->Mutex);                                // Wait for opened/closed signal from simulator
    }                                                                            //
    pthread_mutex_unlock(&bg->Mutex);                                            // Make sure to unlock here before locking the lpr to avoid deadlocks
    usleep(2000);                                                                // Once a car reaches the front of the queue it will wait 2ms before triggering the entrance LPR

    /* ----- Arrive and trigger entrance LPR ----- */
    pthread_mutex_lock(&lpr->Mutex);                                         //
    memcpy(lpr->Plate, my_plate, 6);                                         // Add plate
    printf("Car %.6s: triggered entrance %d LPR\n", lpr->Plate, en_num + 1); //
    //   Make sure we first have control of the info sign before broadcasting so we can wait on it
    pthread_mutex_lock(&is->Mutex);     //
    pthread_cond_broadcast(&lpr->Cond); // Signal that the license plate has been read at the entrance
    pthread_mutex_unlock(&lpr->Mutex);  //

    /* ----- Act on the info from the information sign ----- */
    pthread_cond_wait(&is->Cond, &is->Mutex);
    // Returns 0 if the car is denied access, otherwise the level the car intends to park on
    level = RespondToSignInfo(is->Display, my_plate, 1); //
    pthread_mutex_unlock(&is->Mutex);                    //
    pthread_mutex_lock(&bg->Mutex);                      //
    RemoveFromQueue(my_plate, &ent_queue[en_num]);       // Remove my plate from the entrance queue
    pthread_cond_broadcast(&bg->Cond);                   // Signal that the car has left the entrance queue
    if (level == 0)                                      //
    {                                                    //
        pthread_mutex_unlock(&bg->Mutex);                //
        // pthread_exit(NULL);                           // End thread (car drives away)
        return NULL;
    } //

    /* ----- Wait for the boomgate to open ----- */
    while (bg->Status != 'O')
    {
        pthread_cond_wait(&bg->Cond, &bg->Mutex);
    }
    pthread_mutex_unlock(&bg->Mutex);

    /* ----- Park and trigger the level LPR ----- */
    usleep(10000);                                  // 10ms to go to parking spot
    pthread_mutex_lock(&lvllpr[level - 1]->Mutex);  //
    memcpy(&lvllpr[level - 1]->Plate, my_plate, 6); // Add plate
    // printf("Car %.6s: parked, triggered level %d LPR\n", lvllpr[level - 1]->Plate, level);
    pthread_cond_broadcast(&lvllpr[level - 1]->Cond); // Signal that the license plate has been read at the level
    pthread_mutex_unlock(&lvllpr[level - 1]->Mutex);  //

    /* ----- Leave and trigger the level LPR ----- */
    printf("Car %.6s: parking for %dms\n", my_plate, park_time); //
    usleep(park_time * 1000);                                    // 100-10000ms to leave parking spot
    pthread_mutex_lock(&lvllpr[level - 1]->Mutex);               //
    memcpy(&lvllpr[level - 1]->Plate, my_plate, 6);              // Add plate
    // printf("Car %.6s: leaving, triggered level %d LPR\n", lvllpr[level - 1]->Plate, level);
    pthread_cond_broadcast(&lvllpr[level - 1]->Cond); // Signal that the license plate has been read at the level
    pthread_mutex_unlock(&lvllpr[level - 1]->Mutex);  //

    /* ----- Queue at random exit ----- */
    usleep(10000);                                                  // 10ms to drive to an exit
    printf("Car %.6s: queuing at exit %d\n", my_plate, ex_num + 1); //
    pthread_mutex_lock(&ex_bg->Mutex);                              //
    AddToQueue(my_plate, &ex_queue[ex_num]);                        // Add my plate to the exit queue
    // Only stop waiting once the boomgate is closed and my car is at the front of the queue
    while (ex_bg->Status != 'C' || !ImAtFrontOfQueue(my_plate, &ex_queue[ex_num])) //
    {                                                                              //
        pthread_cond_wait(&ex_bg->Cond, &ex_bg->Mutex);                            // Wait for opened/closed signal from simulator
    }                                                                              //
    pthread_mutex_unlock(&ex_bg->Mutex);                                           // Make sure to unlock here before locking the lpr to avoid deadlocks

    /* ----- Arrive and trigger exit LPR ----- */
    pthread_mutex_lock(&ex_lpr->Mutex); //
    memcpy(ex_lpr->Plate, my_plate, 6); // Add plate
    printf("Car %.6s: triggered exit %d LPR\n", ex_lpr->Plate, ex_num + 1);
    pthread_mutex_lock(&ex_bg->Mutex);     //
    pthread_cond_broadcast(&ex_lpr->Cond); // Signal that the license plate has been read at the exit
    pthread_mutex_unlock(&ex_lpr->Mutex);  //

    /* ----- Wait for the boomgate to open ----- */
    while (ex_bg->Status != 'O')                        //
    {                                                   //
        pthread_cond_wait(&ex_bg->Cond, &ex_bg->Mutex); //
    }
    RemoveFromQueue(my_plate, &ex_queue[ex_num]); // Remove my plate from the exit queue
    pthread_cond_broadcast(&ex_bg->Cond);         // Signal that the car has left the exit queue
    pthread_mutex_unlock(&ex_bg->Mutex);          //

    /* ----- Disappear from existence ----- */
    printf("Car %.6s: Bye!\n", my_plate);
    return NULL;
}

void AddCar()
{
    struct Car2 *a_car; /* pointer to newly added car.     */

    /* create structure with new request */
    a_car = (struct Car2 *)malloc(sizeof(struct Car2));
    if (!a_car)
    { /* malloc failed?? */
        fprintf(stderr, "AddCar: out of memory\n");
        exit(1);
    }

    a_car->plate = GetPlate();
    a_car->next = NULL;

    pthread_mutex_lock(&car_mutex);

    /* add new request to the end of the list, updating list */
    /* pointers as required */
    if (num_cars == 0)
    { /* special case - list is empty */
        cars = a_car;
        last_car = a_car;
    }
    else
    {
        last_car->next = a_car;
        last_car = a_car;
    }

    num_cars++;
    pthread_cond_signal(&car_cond);
    pthread_mutex_unlock(&car_mutex);
}

struct Car2 *GetCar()
{
    struct Car2 *a_car; /* pointer to car. */

    if (num_cars > 0)
    {
        a_car = cars;
        cars = a_car->next;
        if (cars == NULL)
        { /* this was the last car on the list */
            last_car = NULL;
        }
        /* decrease the total number of pending requests */
        num_cars--;
    }
    else
    { /* car list is empty */
        a_car = NULL;
    }

    /* return the car to the caller. */
    return a_car;
}

void *HandleCar()
{
    struct Car2 *a_car; /* pointer to a car. */
    pthread_mutex_lock(&car_mutex);

    while (keep_running)
    {
        if (num_cars > 0) // A car is pending
        {
            a_car = GetCar();
            if (a_car)
            {
                pthread_mutex_unlock(&car_mutex);
                Car(a_car);
                free(a_car->plate);
                free(a_car);
                pthread_mutex_lock(&car_mutex);
            }
        }
        else
        {
            pthread_cond_wait(&car_cond, &car_mutex); // Wait for a car to arrive
        }
    }
    return NULL;
}

void *CarGenerator()
{
    // pthread_t car_thread;
    int thr_id[MAX_SIMULATED_CARS];
    pthread_t car_thread[MAX_SIMULATED_CARS];

    pthread_mutex_init(&car_mutex, NULL);
    pthread_cond_init(&car_cond, NULL);

    for (int i = 0; i < MAX_SIMULATED_CARS; i++)
    {
        thr_id[i] = i;
        pthread_create(&car_thread[i], NULL, HandleCar, (void *)&thr_id[i]);
    }

    while (keep_running)
    {
        pthread_mutex_lock(&RandMutex);
        usleep(((rand() % 100) + 1) * 1000); // 1-100ms
        pthread_mutex_unlock(&RandMutex);

        AddCar(&car_mutex, &car_cond);
    }

    for (int i = 0; i < MAX_SIMULATED_CARS; i++)
    {
        pthread_join(car_thread[i], NULL);
        free(&car_thread[i]);
    }
    printf("All cars out, stopped generating.\n");
    cars_in = 0;
    return NULL;
}

void *Boomgate(void *arg)
{
    // struct arg_struct *args = arguments;
    // int exit_num = args->arg1;
    // struct BoomGate *bg = exbg[exit_num];
    struct BoomGate *bg = arg;
    pthread_mutex_lock(&bg->Mutex);
    bg->Status = 'C';
    while (cars_in)
    {
        while (bg->Status != 'R' && bg->Status != 'L')
        {
            // printf("Boomgate %d: Waiting for signal from manager. BG Status: %c\n", exit_num + 1, bg->Status);
            pthread_cond_wait(&bg->Cond, &bg->Mutex); // Wait for open/close signal from simulator
        }
        usleep(10000); // 10ms to open/close
        if (bg->Status == 'R')
        {
            bg->Status = 'O';
        }
        else if (bg->Status == 'L')
        {
            bg->Status = 'C';
        }
        else if (bg->Status != 'O' && bg->Status != 'C')
        {
            fprintf(stderr, "BG error: boomgate status is not valid\n");
            exit(1);
        }
        pthread_cond_broadcast(&bg->Cond);
    }
    pthread_mutex_unlock(&bg->Mutex);
    printf("Boomgate thread stopped.\n");
    return NULL;
}

void *Temperature(void *arg)
{
    volatile struct TempSensor *temp_sensor = arg;
    // Make the temp sensor temperature change randomly between 20 and 30 degrees every 1-5ms

    if (force_fire == 1)
    {
        temp_sensor->Temperature = rand() % 11 + 20; // 20-30 degrees
        sleep(FORCE_FIRE_AFTER);
        while (keep_running)
        {
            temp_sensor->Temperature = 60;
        }
    }
    else
    {
        while (keep_running)
        {
            usleep(rand() % 4000 + 1000);               // 1-5ms
            temp_sensor->Temperature = rand() % 6 + 20; // 20-26 degrees
        }
    }
    printf("Temperature thread stopped.\n");
    return NULL;
}

// Main function to run first (sets up and then runs the simulator)
int main(int argc, char *argv[])
{
    if (argc < 2 || argc > 2)
    {
        printf("Usage: ./simulator [TEMP TYPE (0 (no fire) 1 (force fire))]\n");
        exit(1);
    }

    force_fire = atoi(argv[1]);
    keep_running = 1;
    cars_in = 1;
    char ignore_this[80];
    srand((unsigned)time(NULL)); // seed the random number generator.

    // Unmap previous memory
    shm_unlink(MEMORYNAME);

    int shm_fd;                                                         // File descriptor
    shm_fd = shm_open(MEMORYNAME, O_CREAT | O_RDWR, 0666);              // Create memory
    ftruncate(shm_fd, 2920);                                            // Configure size of memory
    shm = mmap(0, 2920, PROT_READ | PROT_WRITE, MAP_SHARED, shm_fd, 0); // Map memory
    printf("Memory Setup Completed\n");

    // Setup threading
    pthread_t exit_t[NUMBER_OF_EXITS];         //= malloc(sizeof(pthread_t)*NUMBER_OF_EXITS);
    pthread_t temperature_t[NUMBER_OF_LEVELS]; //= malloc(sizeof(pthread_t)*NUMBER_OF_LEVELS);
    pthread_t entrance_t[NUMBER_OF_ENTRANCES]; //= malloc(sizeof(pthread_t)*NUMBER_OF_ENTRANCES);
    pthread_t cargenerator_t;                  //= malloc(sizeof(pthread_t));

    // Setup shared threading (for mutex)
    pthread_mutexattr_t mutex_attr;                                    // Declare mutex attributes object
    pthread_mutexattr_init(&mutex_attr);                               // Initiaise the mutex attributes
    pthread_mutexattr_setpshared(&mutex_attr, PTHREAD_PROCESS_SHARED); // Set the attributes to allow mutex to be shared between processes

    // Setup shared threading (for conditions)
    pthread_condattr_t cond_attr;                                    // Declare a condition variable attributes object
    pthread_condattr_init(&cond_attr);                               // Initialise the condition variable attributes
    pthread_condattr_setpshared(&cond_attr, PTHREAD_PROCESS_SHARED); // Set the attributes to allow condition variables to be shared between processes

    // Create threads
    for (int i = 0; i < NUMBER_OF_ENTRANCES; i++)
    {
        ent[i] = shm + (i * sizeof(struct Entrance));
        ent_queue[i] = NULL;

        if (pthread_mutex_init(&ent[i]->LPR.Mutex, &mutex_attr) != 0)
        {
            perror("Entrance LPR mutex init failed\n");
        }
        if (pthread_mutex_init(&ent[i]->BG.Mutex, &mutex_attr) != 0)
        {
            perror("Entracne boomgate mutex init failed\n");
        }
        if (pthread_mutex_init(&ent[i]->IS.Mutex, &mutex_attr) != 0)
        {
            perror("Entrance info sign mutex init failed\n");
        }

        if (pthread_cond_init(&ent[i]->LPR.Cond, &cond_attr) != 0)
        {
            perror("Entrance LPR condition init failed\n");
        }
        if (pthread_cond_init(&ent[i]->BG.Cond, &cond_attr) != 0)
        {
            perror("Entrance boomgate condition init failed\n");
        }
        if (pthread_cond_init(&ent[i]->IS.Cond, &cond_attr) != 0)
        {
            perror("Entrance info sign condition init failed\n");
        }

        if (pthread_create(&entrance_t[i], NULL, Boomgate, &ent[i]->BG) != 0)
        {
            perror("Entrance boomgate thread creation failed\n");
        }
    }

    for (int i = 0; i < NUMBER_OF_LEVELS; i++)
    {
        lvllpr[i] = shm + 2400 + (i * 104);
        temp_sensors[i] = shm + 2496 + (i * 104);

        if (pthread_mutex_init(&lvllpr[i]->Mutex, &mutex_attr) != 0)
        {
            perror("Level LPR mutex init failed\n");
        }
        if (pthread_create(&temperature_t[i], NULL, Temperature, temp_sensors[i]) != 0)
        {
            perror("Temperature thread creation failed\n");
        }
    }

    for (int i = 0; i < NUMBER_OF_EXITS; i++)
    {
        exlpr[i] = shm + 1440 + (i * 192);
        exbg[i] = shm + 1536 + (i * 192);

        if (pthread_mutex_init(&exlpr[i]->Mutex, &mutex_attr) != 0)
        {
            perror("Exit LPR mutex init failed\n");
        }
        if (pthread_mutex_init(&exbg[i]->Mutex, &mutex_attr) != 0)
        {
            perror("Exit boomgate mutex init failed\n");
        }

        if (pthread_cond_init(&exlpr[i]->Cond, &cond_attr) != 0)
        {
            perror("Exit LPR condition init failed\n");
        }
        if (pthread_cond_init(&exbg[i]->Cond, &cond_attr) != 0)
        {
            perror("Exit boomgate condition init failed\n");
        }

        ex_queue[i] = NULL;

        if (pthread_create(&exit_t[i], NULL, Boomgate, exbg[i]) != 0)
        {
            perror("Exit boomgate thread creation failed\n");
        }
    }

    *(char *)(shm + 2919) = 1;
    while ((*(char *)(shm + 2919)) == 1)
    {
        usleep(10);
    };

    if (pthread_create(&cargenerator_t, NULL, CarGenerator, NULL) != 0)
    { // Start generating cars
        perror("Car generator thread creation failed\n");
    }

    fgets(ignore_this, 80, stdin);
    keep_running = 0;

    //  Wait for threads to complete
    for (int i = 0; i < NUMBER_OF_ENTRANCES; i++)
    {
        pthread_join(entrance_t[i], NULL);
    }
    for (int i = 0; i < NUMBER_OF_LEVELS; i++)
    {
        pthread_join(temperature_t[i], NULL);
    }
    for (int i = 0; i < NUMBER_OF_EXITS; i++)
    {
        pthread_join(exit_t[i], NULL);
    }

    pthread_join(cargenerator_t, NULL);

    if (munmap(shm, 2920) != 0)
    {
        perror("munmap() failed");
    }
    if (shm_unlink("PARKING") != 0)
    {
        perror("shm_unlink() failed");
    }

    pthread_mutexattr_destroy(&mutex_attr);
    pthread_condattr_destroy(&cond_attr);

    printf("Exit gracefully\n");
    return 0;
}