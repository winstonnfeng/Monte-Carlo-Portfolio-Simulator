#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <unistd.h>
#include <math.h>
#include <errno.h>
#include <time.h>
#include "stocksim.h"


// Reads exactly n bytes from fd into buf.
// Keeps reading if interrupted (EINTR).
// Returns 0 on success, -1 on error or unexpected EOF.
static int read_all(int fd, void *buf, size_t n) {
    size_t bytes_read = 0;
    char *ptr = (char *)buf;

    while (bytes_read < n) {
        ssize_t result = read(fd, ptr + bytes_read, n - bytes_read);

        if (result < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }

        if (result == 0) {
            return -1;
        }

        bytes_read += (size_t)result;
    }

    return 0;
}

// Writes exactly n bytes from buf to fd.
// Keeps writing if interrupted (EINTR).
// Returns 0 on success, -1 on error.
static int write_all(int fd, const void *buf, size_t n) {
    size_t bytes_written = 0;
    const char *ptr = (const char *)buf;

    while (bytes_written < n) {
        ssize_t result = write(fd, ptr + bytes_written, n - bytes_written);

        if (result < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }

        bytes_written += (size_t)result;
    }

    return 0;
}

// Sends a single opcode byte to fd.
// Returns 0 on success, -1 on error.
static int send_opcode(int fd, uint8_t opcode) {
    return write_all(fd, &opcode, sizeof(uint8_t));
}

// Returns a random sample from a standard normal distribution N(0,1).
// Uses the Box Muller transform on two uniform random numbers.
static double randn(void) {
    double u, v, s;

    do {
        u = 2.0 * ((double)rand() / RAND_MAX) - 1.0;
        v = 2.0 * ((double)rand() / RAND_MAX) - 1.0;
        s = u * u + v * v;
    } while (s >= 1.0 || s == 0.0);

    return u * sqrt(-2.0 * log(s) / s);
}

// Returns a result_msg_t containing aggregated statistics.
static result_msg_t simulate(job_msg_t *job) {
    result_msg_t result;
    uint32_t path_index;
    uint32_t step_index;

    result.job_id = job->job_id;
    result.num_paths = job->num_paths;
    result.sum_final = 0.0;
    result.sum_sq_final = 0.0;
    result.min_final = 1e18;
    result.max_final = -1e18;
    result.sum_returns = 0.0;
    result.sum_sq_returns = 0.0;
    result.count_below_var = 0;
    result.sum_below_var = 0.0;

    double drift = (job->mu - 0.5 * job->sigma * job->sigma) * job->dt;
    double vol = job->sigma * sqrt(job->dt);

    double T = job->time_steps * job->dt;
    double var_threshold = job->S0 * exp(
        (job->mu - 0.5 * job->sigma * job->sigma) * T
        - 1.645 * job->sigma * sqrt(T)
    );
    result.var_threshold = var_threshold;

    for (path_index = 0; path_index < job->num_paths; path_index++) {
        double price = job->S0;

        for (step_index = 0; step_index < job->time_steps; step_index++) {
            price = price * exp(drift + vol * randn());
        }

        double log_return = log(price / job->S0);

        result.sum_final += price;
        result.sum_sq_final += price * price;
        result.sum_returns += log_return;
        result.sum_sq_returns += log_return * log_return;

        if (price < result.min_final) {
            result.min_final = price;
        }

        if (price > result.max_final) {
            result.max_final = price;
        }

        if (price < var_threshold) {
            result.count_below_var++;
            result.sum_below_var += price;
        }
    }

    return result;
}

int main(int argc, char *argv[]) {
    if (argc != 3) {
        fprintf(stderr, "usage: worker <read_fd> <write_fd>\n");
        return 1;
    }

    int read_fd = atoi(argv[1]);
    int write_fd = atoi(argv[2]);

    srand((unsigned int)(getpid() ^ (unsigned int)time(NULL)));

    // Signal to supervisor
    int send_result = send_opcode(write_fd, OP_READY);
    if (send_result < 0) {
        fprintf(stderr, "worker %d: failed to send initial OP_READY\n", getpid());
        return 1;
    }

    // Main job loop
    while (1) {
        uint8_t opcode;
        int read_result = read_all(read_fd, &opcode, sizeof(uint8_t));

        if (read_result < 0) {
            fprintf(stderr, "worker %d: lost connection to supervisor\n", getpid());
            break;
        }

        if (opcode == OP_SHUTDOWN) {
            break;
        }

        if (opcode != OP_JOB) {
            fprintf(stderr, "worker %d: unknown opcode 0x%02x\n", getpid(), opcode);
            break;
        }

        // Read the job details
        job_msg_t job;
        int job_read_result = read_all(read_fd, &job, sizeof(job_msg_t));
        if (job_read_result < 0) {
            fprintf(stderr, "worker %d: failed to read job_msg_t\n", getpid());
            break;
        }


        result_msg_t result = simulate(&job);

        int opcode_send = send_opcode(write_fd, OP_RESULT);
        if (opcode_send < 0) {
            fprintf(stderr, "worker %d: failed to send OP_RESULT opcode\n", getpid());
            break;
        }

        int result_send = write_all(write_fd, &result, sizeof(result_msg_t));
        if (result_send < 0) {
            fprintf(stderr, "worker %d: failed to send result_msg_t\n", getpid());
            break;
        }

        // Signal ready for next job
        int ready_send = send_opcode(write_fd, OP_READY);
        if (ready_send < 0) {
            fprintf(stderr, "worker %d: failed to send OP_READY\n", getpid());
            break;
        }
    }

    close(read_fd);
    close(write_fd);
    return 0;
}