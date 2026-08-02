#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <sys/wait.h>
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

static void usage(const char *prog) {
    fprintf(stderr, "Usage: %s [options]\n\n", prog);
    fprintf(stderr, "Asset 1 (default: AAPL):\n");
    fprintf(stderr, "  -t1 <str>  Symbol (default: AAPL)\n");
    fprintf(stderr, "  -s1 <val>  Initial price (default: 150.0)\n");
    fprintf(stderr, "  -m1 <val>  Annual drift (default: 0.10)\n");
    fprintf(stderr, "  -v1 <val>  Volatility (default: 0.25)\n");
    fprintf(stderr, "Asset 2 (default: TSLA):\n");
    fprintf(stderr, "  -t2 <str>  Symbol (default: TSLA)\n");
    fprintf(stderr, "  -s2 <val>  Initial price (default: 200.0)\n");
    fprintf(stderr, "  -m2 <val>  Annual drift (default: 0.15)\n");
    fprintf(stderr, "  -v2 <val>  Volatility (default: 0.55)\n");
    fprintf(stderr, "  -n  <val>  Paths per asset (default: %d)\n",
            WORKERS_PER_SUP * JOBS_PER_WORKER * PATHS_PER_JOB);
}

static void print_asset_summary(summary_msg_t *summary, double initial_price) {
    printf("  Symbol:              %s\n",   summary->symbol);
    printf("  Paths simulated:     %u\n",   summary->total_paths);
    printf("  Initial price:       $%.2f\n", initial_price);
    printf("  Mean final price:    $%.4f\n", summary->mean_final);
    printf("  Std dev (price):     $%.4f\n", summary->std_final);
    printf("  Min final price:     $%.4f\n", summary->min_final);
    printf("  Max final price:     $%.4f\n", summary->max_final);
    printf("  Expected log return: %.4f (%.2f%%)\n",
           summary->expected_return, summary->expected_return * 100.0);
    printf("  Volatility:          %.4f (%.2f%%)\n",
           summary->volatility, summary->volatility * 100.0);
    printf("  Sharpe ratio:        %.4f\n",  summary->sharpe_ratio);
    printf("  VaR (5%% threshold):  $%.4f\n", summary->value_at_risk);
    printf("  P(loss vs VaR):      %.2f%%\n", summary->prob_loss * 100.0);
}

static void print_comparison(summary_msg_t *asset_a, summary_msg_t *asset_b,
                              double s0_a, double s0_b) {
    int score_a = 0;
    int score_b = 0;

    printf("╔══════════════════════════════════════════════════════════╗\n");
    printf("║               COMPARATIVE ANALYSIS                       ║\n");
    printf("╚══════════════════════════════════════════════════════════╝\n\n");

    printf("Expected return:  %s %.4f  vs  %s %.4f  ->  ",
           asset_a->symbol, asset_a->expected_return,
           asset_b->symbol, asset_b->expected_return);
    if (asset_a->expected_return > asset_b->expected_return) {
        printf("%s leads\n", asset_a->symbol);
        score_a++;
    } else {
        printf("%s leads\n", asset_b->symbol);
        score_b++;
    }

    printf("Volatility:       %s %.4f  vs  %s %.4f  ->  ",
           asset_a->symbol, asset_a->volatility,
           asset_b->symbol, asset_b->volatility);
    if (asset_a->volatility < asset_b->volatility) {
        printf("%s less risky\n", asset_a->symbol);
        score_a++;
    } else {
        printf("%s less risky\n", asset_b->symbol);
        score_b++;
    }

    printf("Sharpe ratio:     %s %.4f  vs  %s %.4f  ->  ",
           asset_a->symbol, asset_a->sharpe_ratio,
           asset_b->symbol, asset_b->sharpe_ratio);
    if (asset_a->sharpe_ratio > asset_b->sharpe_ratio) {
        printf("%s better risk-adjusted\n", asset_a->symbol);
        score_a++;
    } else {
        printf("%s better risk-adjusted\n", asset_b->symbol);
        score_b++;
    }

    printf("P(loss vs VaR):   %s %.2f%%  vs  %s %.2f%%  ->  ",
           asset_a->symbol, asset_a->prob_loss * 100.0,
           asset_b->symbol, asset_b->prob_loss * 100.0);
    if (asset_a->prob_loss < asset_b->prob_loss) {
        printf("%s lower downside\n", asset_a->symbol);
        score_a++;
    } else {
        printf("%s lower downside\n", asset_b->symbol);
        score_b++;
    }

    double expected_gain_a = asset_a->mean_final - s0_a;
    double expected_gain_b = asset_b->mean_final - s0_b;
    printf("Expected gain:    %s $%.2f  vs  %s $%.2f\n",
           asset_a->symbol, expected_gain_a,
           asset_b->symbol, expected_gain_b);

    printf("\n--- Recommendation ---\n");

    if (score_a >= score_b) {
        printf("  %s wins on %d/4 criteria.\n", asset_a->symbol, score_a);
    } else {
        printf("  %s wins on %d/4 criteria.\n", asset_b->symbol, score_b);
    }

    printf("  Sharpe ratio: %s=%.4f  %s=%.4f\n",
           asset_a->symbol, asset_a->sharpe_ratio,
           asset_b->symbol, asset_b->sharpe_ratio);
}

int main(int argc, char *argv[]) {
    asset_config_t assets[NUM_SUPERVISORS];
    int i;


    strncpy(assets[0].symbol, "AAPL", sizeof(assets[0].symbol));
    assets[0].S0 = 150.0;
    assets[0].mu = 0.10;
    assets[0].sigma = 0.25;


    strncpy(assets[1].symbol, "TSLA", sizeof(assets[1].symbol));
    assets[1].S0 = 200.0;
    assets[1].mu = 0.15;
    assets[1].sigma = 0.55;

    uint32_t total_paths = (uint32_t)(WORKERS_PER_SUP * JOBS_PER_WORKER
                                      * PATHS_PER_JOB);

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-t1") == 0 && i + 1 < argc) {
            i++;
            strncpy(assets[0].symbol, argv[i], 7);
        } else if (strcmp(argv[i], "-s1") == 0 && i + 1 < argc) {
            i++;
            assets[0].S0 = atof(argv[i]);
        } else if (strcmp(argv[i], "-m1") == 0 && i + 1 < argc) {
            i++;
            assets[0].mu = atof(argv[i]);
        } else if (strcmp(argv[i], "-v1") == 0 && i + 1 < argc) {
            i++;
            assets[0].sigma = atof(argv[i]);
        } else if (strcmp(argv[i], "-t2") == 0 && i + 1 < argc) {
            i++;
            strncpy(assets[1].symbol, argv[i], 7);
        } else if (strcmp(argv[i], "-s2") == 0 && i + 1 < argc) {
            i++;
            assets[1].S0 = atof(argv[i]);
        } else if (strcmp(argv[i], "-m2") == 0 && i + 1 < argc) {
            i++;
            assets[1].mu = atof(argv[i]);
        } else if (strcmp(argv[i], "-v2") == 0 && i + 1 < argc) {
            i++;
            assets[1].sigma = atof(argv[i]);
        } else if (strcmp(argv[i], "-n") == 0 && i + 1 < argc) {
            i++;
            total_paths = (uint32_t)atoi(argv[i]);
        } else {
            usage(argv[0]);
            return 1;
        }
    }

    for (i = 0; i < NUM_SUPERVISORS; i++) {
        assets[i].num_paths = total_paths;
        assets[i].time_steps = TIME_STEPS;
        assets[i].dt = 1.0 / TIME_STEPS;
    }

    printf("╔══════════════════════════════════════════════════════════╗\n");
    printf("║         Monte Carlo Stock Simulator                      ║\n");
    printf("╚══════════════════════════════════════════════════════════╝\n\n");
    printf("Paths per asset: %u  |  Time steps: %d (1 year)\n\n",
           total_paths, TIME_STEPS);
    for (i = 0; i < NUM_SUPERVISORS; i++) {
        printf("  Asset %d: %-6s  S0=$%.2f  mu=%.2f  sigma=%.2f\n",
               i + 1, assets[i].symbol, assets[i].S0,
               assets[i].mu, assets[i].sigma);
    }
    printf("\n");

    // Creating pipe pairs for each supervisor
    int coord_write_pipe[NUM_SUPERVISORS][2]; // Coordinator writes config down
    int coord_read_pipe[NUM_SUPERVISORS][2]; // Coordinator reads summary up
    pid_t supervisor_pids[NUM_SUPERVISORS];

    for (i = 0; i < NUM_SUPERVISORS; i++) {
        if (pipe(coord_write_pipe[i]) < 0) {
            perror("pipe");
            return 1;
        }
        if (pipe(coord_read_pipe[i]) < 0) {
            perror("pipe");
            return 1;
        }
    }

    // Forks both supervisor concurrently
    for (i = 0; i < NUM_SUPERVISORS; i++) {
        pid_t pid = fork();
        if (pid < 0) {
            perror("fork");
            return 1;
        }

        if (pid == 0) {
            int j;
            for (j = 0; j < NUM_SUPERVISORS; j++) {
                close(coord_write_pipe[j][1]);
                close(coord_read_pipe[j][0]);

                if (j != i) {
                    close(coord_write_pipe[j][0]);
                    close(coord_read_pipe[j][1]);
                }
            }

            char read_fd_str[16];
            char write_fd_str[16];
            snprintf(read_fd_str, sizeof(read_fd_str), "%d",
                     coord_write_pipe[i][0]);
            snprintf(write_fd_str, sizeof(write_fd_str), "%d",
                     coord_read_pipe[i][1]);

            execl("./supervisor", "supervisor", read_fd_str, write_fd_str,
                  NULL);
            perror("execl");
            return 1;
        }

        supervisor_pids[i] = pid;
        close(coord_write_pipe[i][0]);
        close(coord_read_pipe[i][1]);
    }

    // Send OP_CONFIG and asset_config_t to each supervisor
    printf("Dispatching asset configurations to supervisors...\n");
    for (i = 0; i < NUM_SUPERVISORS; i++) {
        int opcode_result = send_opcode(coord_write_pipe[i][1], OP_CONFIG);
        if (opcode_result < 0) {
            fprintf(stderr, "failed to send OP_CONFIG to supervisor %d\n", i);
            return 1;
        }

        int config_result = write_all(coord_write_pipe[i][1], &assets[i],
                                      sizeof(asset_config_t));
        if (config_result < 0) {
            fprintf(stderr, "failed to send asset_config_t to supervisor %d\n",
                    i);
            return 1;
        }

        close(coord_write_pipe[i][1]); // end of file
    }

    // Collect OP_SUMMARY + summary_msg_t from each supervisor
    printf("Simulating %u paths per asset across %d workers each...\n\n",
           total_paths, WORKERS_PER_SUP);

    summary_msg_t summaries[NUM_SUPERVISORS];
    for (i = 0; i < NUM_SUPERVISORS; i++) {
        uint8_t op;
        int op_read = read_all(coord_read_pipe[i][0], &op, sizeof(uint8_t));
        if (op_read < 0) {
            fprintf(stderr, "failed to read opcode from supervisor %d\n", i);
            return 1;
        }

        if (op != OP_SUMMARY) {
            fprintf(stderr, "expected OP_SUMMARY from supervisor %d, "
                    "got 0x%02x\n", i, op);
            return 1;
        }

        int summary_read = read_all(coord_read_pipe[i][0], &summaries[i],
                                    sizeof(summary_msg_t));
        if (summary_read < 0) {
            fprintf(stderr, "failed to read summary_msg_t from supervisor "
                    "%d\n", i);
            return 1;
        }

        close(coord_read_pipe[i][0]);
        printf("Received summary for %s\n", summaries[i].symbol);
    }

    // Wait for supervisors to finish
    for (i = 0; i < NUM_SUPERVISORS; i++) {
        int status;
        if (waitpid(supervisor_pids[i], &status, 0) < 0) {
            perror("waitpid");
        } else if (WIFEXITED(status) && WEXITSTATUS(status) != 0) {
            fprintf(stderr, "supervisor %d exited with status %d\n",
                    i, WEXITSTATUS(status));
        }
    }

    // Final results
    printf("\n╔══════════════════════════════════════════════════════════╗\n");
    printf("║                  SIMULATION RESULTS                     ║\n");
    printf("╚══════════════════════════════════════════════════════════╝\n\n");

    for (i = 0; i < NUM_SUPERVISORS; i++) {
        printf("--- Asset %d: %s ---\n",
               i + 1, summaries[i].symbol);
        print_asset_summary(&summaries[i], assets[i].S0);
        printf("\n");
    }

    print_comparison(&summaries[0], &summaries[1],
                     assets[0].S0, assets[1].S0);
    printf("\n");

    return 0;
}