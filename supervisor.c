#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <sys/wait.h>
#include <sys/select.h>
#include <math.h>
#include <errno.h>
#include "stocksim.h"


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

static int send_opcode(int fd, uint8_t opcode) {
    return write_all(fd, &opcode, sizeof(uint8_t));
}



// Sends OP_JOB opcode followed by the job struct to a worker.
// Returns 0 on success, -1 on error.
static int send_job(int fd, job_msg_t *job) {
    int opcode_result = send_opcode(fd, OP_JOB);
    if (opcode_result < 0) {
        return -1;
    }

    int struct_result = write_all(fd, job, sizeof(job_msg_t));
    if (struct_result < 0) {
        return -1;
    }

    return 0;
}

// Fills a job_msg_t struct from the asset config and a job id.
static job_msg_t make_job(uint32_t job_id, uint32_t num_paths,
                           asset_config_t *config) {
    job_msg_t job;

    job.job_id = job_id;
    job.num_paths = num_paths;
    job.time_steps = config->time_steps;
    job.S0 = config->S0;
    job.mu = config->mu;
    job.sigma = config->sigma;
    job.dt = config->dt;
    job.risk_free = RISK_FREE_RATE;

    return job;
}

int main(int argc, char *argv[]) {
    if (argc != 3) {
        fprintf(stderr, "usage: supervisor <read_fd> <write_fd>\n");
        return 1;
    }

    int coordinator_read_fd = atoi(argv[1]);
    int coordinator_write_fd = atoi(argv[2]);

    // Receive asset config from coordinator
    uint8_t opcode;
    int opcode_read = read_all(coordinator_read_fd, &opcode, sizeof(uint8_t));
    if (opcode_read < 0) {
        fprintf(stderr, "supervisor %d: failed to read opcode\n", getpid());
        return 1;
    }

    if (opcode != OP_CONFIG) {
        fprintf(stderr, "supervisor %d: expected OP_CONFIG, got 0x%02x\n",
                getpid(), opcode);
        return 1;
    }

    asset_config_t config;
    int config_read = read_all(coordinator_read_fd, &config,
                               sizeof(asset_config_t));
    if (config_read < 0) {
        fprintf(stderr, "supervisor %d: failed to read asset_config_t\n",
                getpid());
        return 1;
    }

    fprintf(stderr, "[supervisor %d] received config for %s\n",
            getpid(), config.symbol);

    // Create pipes and fork all workers
    int worker_read_pipe[WORKERS_PER_SUP][2]; // Supervisor reads from workers
    int worker_write_pipe[WORKERS_PER_SUP][2]; // Supervisor writes to workers
    pid_t worker_pids[WORKERS_PER_SUP];
    int worker_alive[WORKERS_PER_SUP];
    int i, j;

    for (i = 0; i < WORKERS_PER_SUP; i++) {
        if (pipe(worker_read_pipe[i]) < 0) {
            perror("pipe");
            return 1;
        }
        if (pipe(worker_write_pipe[i]) < 0) {
            perror("pipe");
            return 1;
        }
    }

    for (i = 0; i < WORKERS_PER_SUP; i++) {
        pid_t pid = fork();
        if (pid < 0) {
            perror("fork");
            return 1;
        }

        if (pid == 0) {
            close(coordinator_read_fd);
            close(coordinator_write_fd);

            for (j = 0; j < WORKERS_PER_SUP; j++) {
                close(worker_read_pipe[j][0]);
                close(worker_write_pipe[j][1]);

                if (j != i) {
                    close(worker_read_pipe[j][1]);
                    close(worker_write_pipe[j][0]);
                }
            }

            char read_fd_str[16];
            char write_fd_str[16];
            snprintf(read_fd_str, sizeof(read_fd_str), "%d",
                     worker_write_pipe[i][0]);
            snprintf(write_fd_str, sizeof(write_fd_str), "%d",
                     worker_read_pipe[i][1]);

            execl("./worker", "worker", read_fd_str, write_fd_str, NULL);
            perror("execl");
            return 1;
        }

        worker_pids[i] = pid;
        worker_alive[i] = 1;
        close(worker_write_pipe[i][0]); // Supervisor does not read its own writes
        close(worker_read_pipe[i][1]); // Supervisor does not write worker output
    }

    // Dynamic dispatch
    uint32_t total_jobs = (uint32_t)(WORKERS_PER_SUP * JOBS_PER_WORKER);
    uint32_t paths_per_job = config.num_paths / total_jobs;
    uint32_t next_job_id = 0;
    uint32_t jobs_dispatched = 0;
    int workers_shutdown = 0;

    // Running total
    uint32_t total_paths = 0;
    double sum_final = 0.0;
    double sum_sq_final = 0.0;
    double sum_returns = 0.0;
    double sum_sq_returns = 0.0;
    double global_min = 1e18;
    double global_max = -1e18;
    uint32_t count_below_var = 0;
    double var_threshold = 0.0;

    while (workers_shutdown < WORKERS_PER_SUP) {
        fd_set read_fds;
        FD_ZERO(&read_fds);
        int max_fd = -1;

        for (i = 0; i < WORKERS_PER_SUP; i++) {
            if (worker_alive[i] == 0) {
                continue;
            }
            FD_SET(worker_read_pipe[i][0], &read_fds);
            if (worker_read_pipe[i][0] > max_fd) {
                max_fd = worker_read_pipe[i][0];
            }
        }

        if (max_fd == -1) {
            break;
        }

        int ready = select(max_fd + 1, &read_fds, NULL, NULL, NULL);
        if (ready < 0) {
            if (errno == EINTR) {
                continue;
            }
            perror("select");
            break;
        }

        // See if any worker sent something
        for (i = 0; i < WORKERS_PER_SUP; i++) {
            if (worker_alive[i] == 0) {
                continue;
            }

            if (!FD_ISSET(worker_read_pipe[i][0], &read_fds)) {
                continue;
            }

            uint8_t worker_opcode;
            int wop_read = read_all(worker_read_pipe[i][0], &worker_opcode,
                                    sizeof(uint8_t));
            if (wop_read < 0) {
                fprintf(stderr, "[supervisor %d] worker %d died unexpectedly\n",
                        getpid(), i);
                worker_alive[i] = 0;
                workers_shutdown++;
                continue;
            }

            if (worker_opcode == OP_READY) {
                // Worker is free
                if (jobs_dispatched < total_jobs) {
                    job_msg_t job = make_job(next_job_id, paths_per_job,
                                             &config);
                    next_job_id++;

                    int dispatch_result = send_job(worker_write_pipe[i][1],
                                                   &job);
                    if (dispatch_result < 0) {
                        fprintf(stderr,
                                "[supervisor %d] failed to send job to "
                                "worker %d\n", getpid(), i);
                        worker_alive[i] = 0;
                        workers_shutdown++;
                    } else {
                        jobs_dispatched++;
                        fprintf(stderr,
                                "[supervisor %d] dispatched job %u to "
                                "worker %d\n", getpid(), job.job_id, i);
                    }
                } else {
                    // No more jobs
                    send_opcode(worker_write_pipe[i][1], OP_SHUTDOWN);
                    close(worker_write_pipe[i][1]);
                    close(worker_read_pipe[i][0]);
                    worker_alive[i] = 0;
                    workers_shutdown++;
                }

            } else if (worker_opcode == OP_RESULT) {
                // Worker finished a job
                result_msg_t result;
                int result_read = read_all(worker_read_pipe[i][0], &result,
                                           sizeof(result_msg_t));
                if (result_read < 0) {
                    fprintf(stderr,
                            "[supervisor %d] failed to read result from "
                            "worker %d\n", getpid(), i);
                    worker_alive[i] = 0;
                    workers_shutdown++;
                    continue;
                }

                // Merge worker's result into total
                total_paths += result.num_paths;
                sum_final += result.sum_final;
                sum_sq_final += result.sum_sq_final;
                sum_returns += result.sum_returns;
                sum_sq_returns += result.sum_sq_returns;
                count_below_var += result.count_below_var;

                if (var_threshold == 0.0) {
                    var_threshold = result.var_threshold;
                }

                if (result.min_final < global_min) {
                    global_min = result.min_final;
                }

                if (result.max_final > global_max) {
                    global_max = result.max_final;
                }

                fprintf(stderr,
                        "[supervisor %d] collected result for job %u "
                        "(%u paths)\n",
                        getpid(), result.job_id, result.num_paths);

            } else {
                fprintf(stderr,
                        "[supervisor %d] unknown opcode 0x%02x from "
                        "worker %d\n", getpid(), worker_opcode, i);
                worker_alive[i] = 0;
                workers_shutdown++;
            }
        }
    }

    // Reap all worker processes
    for (i = 0; i < WORKERS_PER_SUP; i++) {
        waitpid(worker_pids[i], NULL, 0);
    }

    if (total_paths == 0) {
        fprintf(stderr, "[supervisor %d] no results collected\n", getpid());
        return 1;
    }

    // Compute statistics
    summary_msg_t summary;
    strncpy(summary.symbol, config.symbol, sizeof(summary.symbol));
    summary.total_paths = total_paths;
    summary.mean_final = sum_final / (double)total_paths;

    double price_variance = (sum_sq_final / (double)total_paths)
                            - (summary.mean_final * summary.mean_final);
    if (price_variance < 0.0) {
        price_variance = 0.0;
    }
    summary.std_final = sqrt(price_variance);
    summary.min_final = global_min;
    summary.max_final = global_max;

    summary.expected_return = sum_returns / (double)total_paths;
    double return_variance  = (sum_sq_returns / (double)total_paths)
                              - (summary.expected_return
                                 * summary.expected_return);
    if (return_variance < 0.0) {
        return_variance = 0.0;
    }
    summary.volatility = sqrt(return_variance);

    if (summary.volatility > 0.0) {
        summary.sharpe_ratio = (summary.expected_return - RISK_FREE_RATE)
                               / summary.volatility;
    } else {
        summary.sharpe_ratio = 0.0;
    }

    summary.value_at_risk = var_threshold;
    summary.prob_loss = (double)count_below_var / (double)total_paths;

    // Send summary to Coordinator
    int summary_opcode = send_opcode(coordinator_write_fd, OP_SUMMARY);
    if (summary_opcode < 0) {
        fprintf(stderr, "[supervisor %d] failed to send OP_SUMMARY\n",
                getpid());
        return 1;
    }

    int summary_write = write_all(coordinator_write_fd, &summary,
                                  sizeof(summary_msg_t));
    if (summary_write < 0) {
        fprintf(stderr, "[supervisor %d] failed to send summary_msg_t\n",
                getpid());
        return 1;
    }

    fprintf(stderr, "[supervisor %d] sent summary for %s\n",
            getpid(), config.symbol);

    close(coordinator_read_fd);
    close(coordinator_write_fd);
    return 0;
}