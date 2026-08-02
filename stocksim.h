#ifndef STOCKSIM_H
#define STOCKSIM_H

#include <stdint.h>

#define NUM_SUPERVISORS 2   // one per asset
#define WORKERS_PER_SUP 3   // workers under each supervisor
#define JOBS_PER_WORKER 4   // jobs dispatched per worker
#define PATHS_PER_JOB 2500    // price paths per job
#define TIME_STEPS 252    // trading days in one year
#define RISK_FREE_RATE 0.05    // annual risk-free rate (5%)
#define VAR_PERCENTILE 0.05    // Value at Risk at 5th pctile

#define OP_CONFIG 0x01   // followed by asset_config_t
#define OP_JOB 0x02   // followed by job_msg_t
#define OP_READY 0x03   // worker is free
#define OP_RESULT 0x04   // followed by result_msg_t
#define OP_SUMMARY 0x05   // followed by summary_msg_t
#define OP_SHUTDOWN 0x06   // no payload, exit

//  COORDINATOR -> SUPERVISOR

//  asset_config_t
typedef struct {
    char symbol[8];         // asset symbol, e.g. "AAPL"
    double S0;              // initial stock price
    double mu;              // annual drift (expected return)
    double sigma;           // annual volatility
    uint32_t num_paths;     // total price paths to simulate
    uint32_t time_steps;    // number of time steps per path
    double dt;              // time step size = 1/time_steps
} asset_config_t;


// SUPERVISOR -> WORKER

// job_msg_t
typedef struct {
    uint32_t job_id;       // unique job identifier
    uint32_t num_paths;    // price paths to simulate
    uint32_t time_steps;   // steps per path
    double S0;             // initial price
    double mu;             // annual drift
    double sigma;          // annual volatility
    double dt;             // time step = 1/time_steps
    double risk_free;      // risk-free rate for Sharpe ratio
} job_msg_t;


// WORKER -> SUPERVISOR

// result_msg_t
typedef struct {
    uint32_t job_id;             // matches the dispatched job_id
    uint32_t num_paths;          // paths completed
    double sum_final;            // sum of final prices
    double sum_sq_final;         // sum of squares of final prices
    double min_final;            // minimum final price
    double max_final;            // maximum final price
    double sum_returns;          // sum of log returns
    double sum_sq_returns;       // sum of squared log returns
    double var_threshold;        // 5th percentile final price
    double sum_below_var;        // paths that finished below VaR
    uint32_t count_below_var;    // number of paths below VaR
} result_msg_t;


// SUPERVISOR -> COORDINATOR

// summary_msg_t
typedef struct {
    char symbol[8];          // asset symbol
    uint32_t total_paths;    // total paths simulated
    double mean_final;       // mean final price
    double std_final;        // std dev of final price
    double min_final;        // minimum final price seen
    double max_final;        // maximum final price seen
    double expected_return;  // mean annualized log return
    double volatility;       // std dev of log returns
    double sharpe_ratio;     // (E[r] - rf) / vol
    double value_at_risk;    // 5th percentile loss threshold
    double prob_loss;        // fraction of paths ending < S0
} summary_msg_t;

#endif // STOCKSIM_H */