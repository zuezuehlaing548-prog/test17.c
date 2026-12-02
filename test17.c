/*
 * 과제 17: 보간 탐색과 색인 검색의 성능 분석
 * 컴파일: gcc -O2 -o search_analysis search_analysis.c
 * 실행  : ./search_analysis dataset_id_ascending.csv
 *
 * 비교 횟수 기준 (모든 탐색에 똑같이 적용):
 *   "검색 키를 배열(또는 색인표)의 값과 비교하는 것" 1번 = 1회
 *   (작다/같다/크다 3가지 결과가 나오는 비교도 1회로 센다)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
static double now_ns(void) {
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart * 1e9 / (double)f.QuadPart;
}
#else
#include <time.h>
static double now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1e9 + (double)ts.tv_nsec;
}
#endif

#define MAX_N      40000
#define REPEAT     2000    /* 실험 1: 키 하나당 반복 횟수 */
#define REPEAT2    1000    /* 실험 2: 키 하나당 반복 횟수 */
#define BUILD_REP  300     /* 색인표 생성 반복 횟수 */

typedef struct {
    int  id;
    char name[32];
    int  total;
} Student;

typedef struct {
    int max_total;   /* 구간의 최대 총점 */
    int start_pos;   /* 구간이 시작하는 데이터 위치 */
} IndexEntry;

static Student st[MAX_N];
static int     tot[MAX_N];   /* 정렬된 총점 배열 */
static int     N = 0;

static long long g_cmp = 0;  /* 비교 횟수 카운터 */
static volatile long long g_sink = 0; /* 컴파일러가 탐색을 지우지 못하게 */

/* 키와 값을 비교 (1회로 센다) */
static inline int cmp(int key, int value) {
    g_cmp++;
    return (key > value) - (key < value);
}

/* ---------- 데이터 읽기 ---------- */
static int cmp_student(const void *a, const void *b) {
    const Student *x = a, *y = b;
    if (x->total != y->total) return x->total - y->total;
    return x->id - y->id;
}

static int load_csv(const char *path) {
    FILE *fp = fopen(path, "r");
    if (!fp) return 0;
    char line[256];
    if (!fgets(line, sizeof line, fp)) { fclose(fp); return 0; } /* 헤더 건너뛰기 */
    while (fgets(line, sizeof line, fp) && N < MAX_N) {
        int id, k, e, m;
        char name[32];
        if (sscanf(line, "%d,%31[^,],%*[^,],%d,%d,%d", &id, name, &k, &e, &m) == 5) {
            st[N].id = id;
            strcpy(st[N].name, name);
            st[N].total = k + e + m;
            N++;
        }
    }
    fclose(fp);
    qsort(st, N, sizeof(Student), cmp_student);
    for (int i = 0; i < N; i++) tot[i] = st[i].total;
    return 1;
}

/* ---------- 이진 탐색 / 보간 탐색 (하나를 찾으면 그 위치 반환) ---------- */
static int binary_search(int key) {
    int lo = 0, hi = N - 1;
    while (lo <= hi) {
        int mid = lo + (hi - lo) / 2;
        int c = cmp(key, tot[mid]);
        if (c == 0) return mid;
        if (c < 0) hi = mid - 1; else lo = mid + 1;
    }
    return -1;
}

static int interpolation_search(int key) {
    int lo = 0, hi = N - 1;
    while (lo <= hi) {
        /* 키가 범위 밖이면 바로 실패 (이 비교도 센다) */
        if (cmp(key, tot[lo]) < 0 || cmp(key, tot[hi]) > 0) return -1;
        if (tot[lo] == tot[hi]) return lo;   /* 범위 안인데 값이 전부 같으면 키와 같다 */
        long long pos = lo + (long long)(key - tot[lo]) * (hi - lo) / (tot[hi] - tot[lo]);
        int c = cmp(key, tot[pos]);
        if (c == 0) return (int)pos;
        if (c < 0) hi = (int)pos - 1; else lo = (int)pos + 1;
    }
    return -1;
}

/* 찾은 위치 양옆으로 같은 총점 학생을 모두 센다 (두 방법에 똑같이 사용) */
static int collect_dups(int idx, int key) {
    int l = idx, r = idx;
    while (l - 1 >= 0 && cmp(key, tot[l - 1]) == 0) l--;
    while (r + 1 < N   && cmp(key, tot[r + 1]) == 0) r++;
    return r - l + 1;
}

/*  색인 검색  */
static IndexEntry *idx_table = NULL;
static int idx_m = 0, idx_block = 0;

static void build_index(int m) {
    idx_m = m;
    idx_block = (N + m - 1) / m;           /* 구간 크기 (올림) */
    if (idx_table) free(idx_table);
    idx_table = malloc(sizeof(IndexEntry) * m);
    int cnt = 0;
    for (int s = 0; s < N; s += idx_block) {
        int e = s + idx_block - 1;
        if (e >= N) e = N - 1;
        idx_table[cnt].start_pos = s;
        idx_table[cnt].max_total = tot[e];
        cnt++;
    }
    idx_m = cnt;                            /* 실제 구간 수 */
}

/* index_cmp: 색인표 비교 횟수, inner_cmp: 구간 안 비교 횟수 */
static long long index_cmp, inner_cmp;

static int index_search(int key) {
    int b = 0;
    while (b < idx_m) {                     /* 색인표 순차 확인 */
        index_cmp++;
        if (cmp(key, idx_table[b].max_total) <= 0) break;
        b++;
    }
    if (b == idx_m) return -1;
    int start = idx_table[b].start_pos;
    int end = start + idx_block - 1;
    if (end >= N) end = N - 1;
    for (int j = start; j <= end; j++) {    /* 구간 안 순차 탐색 */
        inner_cmp++;
        int c = cmp(key, tot[j]);
        if (c == 0) return j;               /* 구간에서 처음 나온 위치 */
        if (c < 0) return -1;
    }
    return -1;
}

/*  실험 도구  */
static int count_equal(int key) {            /* 정답 확인용 (비교 횟수에 안 센다) */
    int c = 0;
    for (int i = 0; i < N; i++) if (tot[i] == key) c++;
    return c;
}

typedef struct { double avg_cmp, avg_ns, avg_dup_cmp; } Result;

/* 방법 1=이진, 2=보간 */
static Result run_method(int method, const int *keys, int nk) {
    Result r;
    long long total_cmp = 0, dup_cmp = 0;
    for (int i = 0; i < nk; i++) {
        /* 비교 횟수 (결정적이라 한 번만 센다) */
        g_cmp = 0;
        int idx = (method == 1) ? binary_search(keys[i]) : interpolation_search(keys[i]);
        total_cmp += g_cmp;
        /* 중복 처리 + 정답 확인 */
        g_cmp = 0;
        int found = (idx >= 0) ? collect_dups(idx, keys[i]) : 0;
        dup_cmp += g_cmp;
        if (found != count_equal(keys[i])) {
            printf("!! 오류: 키 %d 결과 불일치 (%d vs %d)\n", keys[i], found, count_equal(keys[i]));
        }
    }
    /* 실행시간 */
    double t0 = now_ns();
    for (int rep = 0; rep < REPEAT; rep++)
        for (int i = 0; i < nk; i++)
            g_sink += (method == 1) ? binary_search(keys[i]) : interpolation_search(keys[i]);
    double t1 = now_ns();
    r.avg_cmp = (double)total_cmp / nk;
    r.avg_ns = (t1 - t0) / ((double)REPEAT * nk);
    r.avg_dup_cmp = (double)dup_cmp / nk;
    return r;
}

int main(int argc, char **argv) {
    const char *path = (argc > 1) ? argv[1] : "dataset_id_ascending.csv";
    if (!load_csv(path)) { printf("파일을 열 수 없습니다: %s\n", path); return 1; }

    int mn = tot[0], mx = tot[N - 1];

    /* ----- 검색 키 선택 ----- */
    int all_keys[32], nall = 0;
    /* 성공 키: 데이터의 5%, 15%, ... 95% 위치의 총점 + 최솟값 + 최댓값 */
    for (int p = 5; p <= 95; p += 10) all_keys[nall++] = tot[(long long)N * p / 100];
    all_keys[nall++] = mn;
    all_keys[nall++] = mx;
    /* 실패 키: 범위 안에 없는 총점 3개 + 범위 밖 2개 */
    int nf = 0;
    for (int v = mn + 1; v < mx && nf < 3; v++)
        if (count_equal(v) == 0) { all_keys[nall++] = v; nf++; }
    all_keys[nall++] = mn - 5;
    all_keys[nall++] = mx + 5;

    /* ----- 실험 1 ----- */
    Result b = run_method(1, all_keys, nall);
    Result p = run_method(2, all_keys, nall);
    printf("[Experiment 1]\n");
    printf("Method               Avg.Comparisons    Avg.Time(ns)\n");
    printf("--------------------------------------------------------\n");
    printf("Binary Search            %8.2f          %8.1f\n", b.avg_cmp, b.avg_ns);
    printf("Interpolation Search     %8.2f          %8.1f\n\n", p.avg_cmp, p.avg_ns);

    /* ----- 실험 2 ----- */
    int ms[] = {5, 10, 20, 50, 100, 150, 200, 250, 300, 400, 500, 1000};
    int nm = sizeof(ms) / sizeof(ms[0]);
    double build_us[16];
    double best_cmp = 1e18, best_ns = 1e18;
    int best_m = 0;

    printf("[Experiment 2]\n");
    printf("Index Size (m)    Avg.Comparisons    Avg.Time(ns)\n");
    printf("--------------------------------------------------------\n");
    for (int mi = 0; mi < nm; mi++) {
        int m = ms[mi];

        /* 색인표 생성 비용 (검색 비용과 따로 측정) */
        double b0 = now_ns();
        for (int r = 0; r < BUILD_REP; r++) build_index(m);
        double b1 = now_ns();
        build_us[mi] = (b1 - b0) / BUILD_REP / 1000.0;

        /* 비교 횟수 (색인표 비교 + 구간 안 비교) */
        long long tc = 0;
        for (int i = 0; i < nall; i++) {
            g_cmp = 0;
            int idx = index_search(all_keys[i]);
            tc += g_cmp;
            int found = (idx >= 0) ? collect_dups(idx, all_keys[i]) : 0;
            if (found != count_equal(all_keys[i]))
                printf("!! 오류: m=%d 키 %d 결과 불일치\n", m, all_keys[i]);
        }
        double avg_cmp = (double)tc / nall;

        /* 실행시간 */
        double t0 = now_ns();
        for (int rep = 0; rep < REPEAT2; rep++)
            for (int i = 0; i < nall; i++) g_sink += index_search(all_keys[i]);
        double t1 = now_ns();
        double avg_ns = (t1 - t0) / ((double)REPEAT2 * nall);

        printf("%-17d %10.2f          %8.1f\n", m, avg_cmp, avg_ns);

        /* 가장 좋은 m: 비교 횟수가 가장 적은 m (같으면 시간이 짧은 m) */
        if (avg_cmp < best_cmp || (avg_cmp == best_cmp && avg_ns < best_ns)) {
            best_cmp = avg_cmp; best_ns = avg_ns; best_m = m;
        }
    }
    printf("\nBest Index Size : %d\n\n", best_m);

    printf("[Index Build Time]\n");
    printf("Index Size (m)    Build Time(us)\n");
    printf("--------------------------------\n");
    for (int mi = 0; mi < nm; mi++) printf("%-17d %10.2f\n", ms[mi], build_us[mi]);
    return 0;
}
