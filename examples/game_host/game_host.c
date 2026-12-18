#include <lucid/lucid.h>

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>

typedef struct frame_input {
    int64_t frame;
    int64_t points;
} frame_input;

/* The engine owns this data. The script can only ask for the current frame. */
static lucid_status points_for_frame(void *context, const lucid_value *args,
                                     uint32_t count, lucid_value *result,
                                     lucid_error *error)
{
    const frame_input *input = context;
    if (count != 1 || args[0].kind != LUCID_VALUE_INT ||
        args[0].as.integer != input->frame)
    {
        lucid_error_set_message(error, LUCID_ERR_HOST, "requested frame is not current");
        return LUCID_ERR_HOST;
    }
    *result = lucid_value_int(input->points);
    return LUCID_OK;
}

static unsigned char *read_asset(const char *path, size_t *length)
{
    FILE *file = fopen(path, "rb");
    if (file == NULL)
    {
        perror(path);
        return NULL;
    }

    unsigned char *bytes = NULL;
    /* A small, seekable asset is enough for the demo. This is a host limit. */
    long size = fseek(file, 0, SEEK_END) == 0 ? ftell(file) : -1;
    if (size > 0 && size <= 4L * 1024 * 1024 && fseek(file, 0, SEEK_SET) == 0)
    {
        bytes = malloc((size_t)size);
        if (bytes != NULL && fread(bytes, 1, (size_t)size, file) == (size_t)size)
        {
            *length = (size_t)size;
            fclose(file);
            return bytes;
        }
    }
    fprintf(stderr, "%s: could not read nonempty asset (limit 4 MiB)\n", path);
    free(bytes);
    fclose(file);
    return NULL;
}

static int check(lucid_status status, const char *operation, const lucid_error *error)
{
    if (status == LUCID_OK)
    {
        return 1;
    }
    fprintf(stderr, "%s failed (status %d): %s", operation, (int)status, error->message);
    if (error->source[0] != '\0')
    {
        fprintf(stderr, " [%s:%" PRIu32 ":%" PRIu32 "]",
                error->source, error->line, error->column);
    }
    fputc('\n', stderr);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc != 2)
    {
        fprintf(stderr, "usage: game_host <gameplay.lux>\n");
        return EXIT_FAILURE;
    }

    size_t length = 0;
    unsigned char *bytes = read_asset(argv[1], &length);
    if (bytes == NULL)
    {
        return EXIT_FAILURE;
    }

    const uint64_t fuel_per_slice = 1000;
    const int64_t frame_points[] = {10, 15};
    frame_input input = {0, 0};
    const lucid_host_import binding = {
        lucid_str_from_cstr("gameplay.pointsForFrame"), points_for_frame, &input
    };
    lucid_runtime *runtime = NULL;
    lucid_module module = {0};
    lucid_instance instance = {0};
    lucid_error error = {0};
    int exit_code = EXIT_FAILURE;

    if (!check(lucid_runtime_create(&runtime, &error), "create runtime", &error))
    {
        goto cleanup;
    }
    lucid_status status = lucid_module_load(runtime, bytes, length, &module, &error);
    free(bytes); /* The runtime copies the module bytes during load. */
    bytes = NULL;
    if (!check(status, "load module", &error) ||
        !check(lucid_instance_create(runtime, module, NULL, &binding, 1, &instance, &error),
               "create instance", &error))
    {
        goto cleanup;
    }

    for (size_t i = 0; i < sizeof(frame_points) / sizeof(frame_points[0]); ++i)
    {
        const int64_t frame = (int64_t)i + 1;
        const lucid_value arg = lucid_value_int(frame);
        lucid_run_outcome outcome;
        lucid_task task = {0};
        lucid_value result;
        if (!check(lucid_call(runtime, instance, lucid_str_from_cstr("gameplay.Update"),
                              &arg, 1, fuel_per_slice, &outcome, &task, &result, &error),
                   "start Update", &error))
        {
            goto cleanup;
        }
        if (outcome != LUCID_RUN_SUSPENDED)
        {
            fprintf(stderr, "expected Update to yield with wait\n");
            goto cleanup;
        }

        /* In a real loop, queue the task and resume when frame input is ready. */
        input.frame = frame;
        input.points = frame_points[i];
        if (!check(lucid_task_run(runtime, task, fuel_per_slice, LUCID_STEP_CONTINUE,
                                  &outcome, &result, &error),
                   "resume Update", &error))
        {
            goto cleanup;
        }
        if (outcome != LUCID_RUN_DONE || result.kind != LUCID_VALUE_INT)
        {
            fprintf(stderr, "expected resumed Update to return an Int\n");
            goto cleanup;
        }
        if (!check(lucid_task_release(runtime, task, &error), "release task", &error))
        {
            goto cleanup;
        }
        printf("frame %" PRId64 ": score %" PRId64 "\n", frame, result.as.integer);
    }

    if (check(lucid_instance_destroy(runtime, instance, &error), "destroy instance", &error) &&
        check(lucid_module_release(runtime, module, &error), "release module", &error))
    {
        exit_code = EXIT_SUCCESS;
    }

cleanup:
    /* Also releases any instance, task, or module still owned on failure. */
    lucid_runtime_destroy(runtime);
    free(bytes);
    return exit_code;
}
